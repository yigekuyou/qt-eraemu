#include "ast/name_pool.h"
#include "../GameData/game_paths.h"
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

#include "user_defined_variable_data.h"
#include <QCoreApplication>
#include "era_parse_table.h"
#include "GameData/file_system_io.h"   // FileSystem::resolvePathCase（加载前还原真实大小写）
#include "load_passes.h"
#include "ast/function_types.h"
#include "ast/strform_parser.h"
#include "constant_table.h"
#include "text_encoding.h"

#include <QDir>
#include <algorithm>
#include <QFileInfo>
#include <QtConcurrent/QtConcurrent>
#include <QThreadPool>
#include <QElapsedTimer>
#include <QDebug>
#include <QSet>
#include <QFutureWatcher>

void ErbLoader::reportReadFailures(const QStringList& files) {
    constexpr int maxLoggedFailures = 20;
    for (qsizetype i = 0; i < files.size() && i < maxLoggedFailures; ++i) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[load] ERB/ERH 读取失败:")
                   << files.at(i);
    }
    if (files.size() > maxLoggedFailures) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[load] ERB/ERH 读取失败文件总数:")
                   << files.size();
    }
}

// ERB 子目录递归扫描深度上限：仅作防御，避免异常目录树导致递归失控。
// Emuera 本身不限制子目录深度；这里保留一个足够大的上限，且统一使用 255
//（Windows 路径/目录层级的兼容上限），不能因为正常的深层数据目录漏载脚本。
static constexpr int kMaxScanDepth = 255;

// 脚本名 = **相对装载根目录的路径**（含扩展名）。
// 对齐 C# Config.GetFiles 返回的 KeyValuePair<相対パス, 完全パス>：脚本名是
// 相对路径而不是 basename，所以不同子目录下的同名 .ERB 是**不同脚本**，不会
// 互相覆盖。eraMegaten 有 512 组同名文件（mod 的「空ファイル化」惯例），
// 旧实现用 basename -> m_scripts 后写覆盖先写，被覆盖文件的 @label 还会
// 指向赢家文件的行号（跨文件跳错）。
QString ErbLoader::scriptNameFor(const QString& root, const QString& filePath) {
    if (GamePaths::isContent(filePath)) return filePath; // unique even for opaque IDs
    const QString abs = QFileInfo(filePath).absoluteFilePath();
    if (!root.isEmpty()) {
        const QDir rootDir(QFileInfo(root).absoluteFilePath());
        const QString rel = rootDir.relativeFilePath(abs);
        if (!rel.startsWith(QLatin1String("..")) && !QDir::isAbsolutePath(rel)) {
            return QDir::fromNativeSeparators(rel);
        }
    }
    return QFileInfo(abs).fileName();
}

ErbLoader::ErbLoader(QObject* parent) : QObject(parent), m_parseTable(nullptr) {
    if (QCoreApplication::instance())
        setDebugMode(QCoreApplication::arguments().contains(QStringLiteral("--debug")));
    // 装载心跳：异步装载期间由主线程定时读取后台阶段/进度原子量，
    // 打印「装载心跳：阶段=… 进度=… 已耗时=…」，并把同一份快照转发给 UI
    // （loadHeartbeat → EraEngine 的 loadStage/loadProcessed/… 属性）。
    // 详见 LoadStage 的说明：eraTW 在 Android SAF 上是分钟级，中间窗口必须留痕。
    m_heartbeat.setParent(this);
    m_heartbeat.setInterval(1000);   // 上报周期 1Hz（Android SAF 忙时也不能静默）
    m_heartbeat.setTimerType(Qt::CoarseTimer);
    connect(&m_heartbeat, &QTimer::timeout, this, &ErbLoader::onHeartbeat);
}

ErbLoader::~ErbLoader() {
    cancelAndWait();
}

void ErbLoader::setParseTable(EraParseTable* parseTable) {
    m_parseTable = parseTable;
    if (m_parseTable) m_parseTable->setStrictLoadDiagnostics(true);
}

std::optional<QString> ErbLoader::readFileContent(const QString& filePath) const {
    // 编码按文件嗅探（BOM → UTF-8 → Shift-JIS → Latin-1）：
    // 同一游戏目录里 UTF-8 的汉化 ERB 与 Shift-JIS 的原始 ERB 可以共存。
    //
    // 大小写：先用引擎自带的「扫目录还原真实文件名」把整条路径逐段还原
    //（= Windows 的大小写不敏感文件系统在 Linux 上的模拟）。否则「在 Windows 上
    // 能跑、到 Linux 就 file not found」——脚本/头文件/include 里写的
    // `Foo.ERB` 而磁盘上是 `foo.erb` 时必然踩中。已在磁盘上存在时走快路径。
    const QString realPath = m_fileSystem ? m_fileSystem->resolvePath(filePath)
                                         : FileSystem::resolvePathCase(filePath);
    if (realPath.isEmpty()) return std::nullopt;
    QFile file(realPath);
    if (!file.open(QIODevice::ReadOnly)) return std::nullopt;
    const QByteArray bytes = file.readAll();
    // readAll may return partial or empty data after an I/O error.
    if (file.error() != QFileDevice::NoError) return std::nullopt;
    return TextCodecUtil::decode(bytes, m_readEncoding);
}

std::optional<QString> ErbLoader::readForScan(const QString& filePath,
                                              const HeaderReads& headers) const {
    const auto header = headers.constFind(filePath);
    if (header != headers.constEnd()) return header.value();
    return readFileContent(filePath);
}

// ---------------------------------------------------------------------------
// 预处理与 _Rename.csv
// ---------------------------------------------------------------------------
ErbPreprocessed ErbLoader::prepareLines(const QString& content, const QString& fileName,
                                        QStringList* warnings) const {
    return m_preprocessor.process(content, warnings, fileName);
}

bool ErbLoader::loadRenameFile(const QString& filePath) {
    const auto text = readFileContent(filePath);
    if (!text) return false;
    m_preprocessor.setRenameMap(ErbPreprocessor::parseRenameCsv(*text));
    return true;
}

void ErbLoader::tryAutoLoadRename(const QString& dirPath) {
    if (!m_autoLoadRename || !m_preprocessor.renameMap().isEmpty()) return;
    if (dirPath.isEmpty()) return;

    QString diagnostic;
    QStringList candidates;
    if (!m_fileSystem) {
        candidates = GamePaths::renameDirectories(dirPath, m_csvDirectory, &diagnostic);
    } else if (!m_csvDirectory.isEmpty()) {
        candidates.append(m_csvDirectory);
    } else if (GamePaths::isContent(dirPath)) {
        candidates = GamePaths::renameDirectories(dirPath, {}, &diagnostic);
    } else {
        // Match sibling CSV discovery without enumerating the provider again.
        const QString parent = QFileInfo(dirPath).absolutePath();
        if (const DirNode* tree = m_fileSystem->treeDirectory(parent)) {
            QList<const DirNode*> csvDirs;
            for (const DirNode& child : tree->subdirs) {
                if (child.name.compare(QLatin1String("CSV"), Qt::CaseInsensitive) == 0)
                    csvDirs.append(&child);
            }
            std::sort(csvDirs.begin(), csvDirs.end(), [](const DirNode* a, const DirNode* b) {
                return a->name < b->name;
            });
            for (const DirNode* child : csvDirs) candidates.append(child->path);
            candidates.append(tree->path);
        }
    }
    if (!diagnostic.isEmpty()) qWarning().noquote() << "[load]" << diagnostic << dirPath;
    for (const QString& dir : candidates) {
        QList<DirEntry> entries;
        if (m_fileSystem) {
            const DirNode* tree = m_fileSystem->treeDirectory(dir);
            if (!tree) continue;
            entries = tree->files;
            std::sort(entries.begin(), entries.end(), [](const DirEntry& a, const DirEntry& b) {
                return a.name < b.name;
            });
        } else {
            const QFileInfoList infos = QDir(dir).entryInfoList(QDir::Files, QDir::Name);
            for (const QFileInfo& entry : infos)
                entries.append({entry.fileName(), entry.absoluteFilePath()});
        }
        for (const DirEntry& entry : entries) {
            if (entry.name.compare(QLatin1String("_Rename.csv"), Qt::CaseInsensitive) != 0) continue;
            const QString renamePath = entry.path;
            bool ok = false;
            const QString text = TextCodecUtil::readFile(renamePath, m_readEncoding, nullptr, &ok);
            if (!ok) {
                qWarning() << QCoreApplication::translate("LoadWarnings", "[load] _Rename.csv 读取失败:") << renamePath;
                continue;
            }
            const ErbPreprocessor::RenameMap map = ErbPreprocessor::parseRenameCsv(text);
            qInfo().noquote() << "[load] _Rename.csv 自动装载:" << renamePath
                              << "词条" << map.size() << "条";
            m_preprocessor.setRenameMap(map);
            return;
        }
    }
}

// ---------------------------------------------------------------------------
// 文件收集
// ---------------------------------------------------------------------------
QStringList ErbLoader::collectFiles(const QString& dirPath, int depth) const {
    QStringList out;
    if (dirPath.isEmpty() || depth > kMaxScanDepth) return out;
    if (m_fileSystem) {
        if (const DirNode* tree = m_fileSystem->treeDirectory(dirPath))
            return collectFiles(*tree, depth);
        qWarning() << QCoreApplication::translate("LoadWarnings", "[load] ERB 子目录不可读，跳过:") << dirPath;
        return out;
    }

    QDir dir(dirPath);
    if (!dir.exists()) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[load] ERB 子目录不可读，跳过:") << dirPath;
        return out;
    }

    // 心跳：枚举阶段以「已访问目录数」为进度（总目录数未知，故 total 用 -1）。
    // 目录枚举在 Android SAF 上是每次一趟 DocumentsContract 往返（列出全部
    // 子项），eraTW 有 ~200 个 ERB 子目录；心跳让这一段不再静默。
    bumpLoadStage(1);

    // 顺序与 C# Config.getFiles 对齐：原版（Emuera/Config/Config.cs:349-379）
    // 子目录先，ee 版（emuera.em/Emuera/Runtime/Config/Config.cs:401-420）本目录
    // 文件先。两者的同名裁决都是 first-wins（ee 版 LabelDictionary.cs:41-52）。
    // DeepFirst 使用 QString CaseInsensitive；ShallowFirst 对照 ee 版的
    // Array.Sort(filepaths) 使用 .NET 当前文化序，本移植保留 QString 码点序，
    // 并不等价。默认保持有序以固定同名首胜；显式 SortWithFilename=NO 时
    // 不调用比较器，保留 provider 枚举顺序（包括目录）。
    const auto ordinalIgnoreCaseLess = [](const QString& a, const QString& b) {
        return QString::compare(a, b, Qt::CaseInsensitive) < 0;
    };
    const auto codePointLess = [](const QString& a, const QString& b) {
        return QString::compare(a, b, Qt::CaseSensitive) < 0;
    };

    // 一次 entryInfoList 取全（含隐藏/系统项），再在内存里分成「目录」与
    // 「*.ERB/*.ERH 文件」。**不要**分两次调用（旧实现 entryList(Dirs) +
    // entryInfoList(名字过滤)）：content:// 上每次调用都是一整趟全目录枚举，
    // 每个目录白跑一趟——Android 上这正是「枚举慢」的一半来源。
    // NoSort (-1) 会沿用 QDir 默认名字排序；只有 Unsorted 才保留枚举顺序。
    const QFileInfoList entries = dir.entryInfoList(
        QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Unsorted);

    // 子项路径**直接复用 provider 给回来的 URI**（QFileInfo::absoluteFilePath()），
    // 不再逐项走 GamePaths::join（其快路径每次都要一次 QFileInfo::exists 探测）。
    // 真机实测（OnePlus/Android 16，eraH 920 文件 / 114 目录）：枚举阶段约 1000 次
    // provider 往返，占满 64s 装载总时长里的约 53s（≈51ms/次）—— 这是设备上最大
    // 的单笔开销。条目名来自 provider 自己的列表，所以「父文档 + 子名」这一形态由
    // provider 保证；若某个 provider 的文档 ID 不可拼接，后续**读取**会失败并逐条
    // 告警（见 prepareLoad 的读取失败计数），不会像旧代码那样静默丢脚本。
    // 本地路径仍走 GamePaths::join（= QDir::filePath），保持原有的相对/绝对形态。
    const auto childPath = [&dirPath](const QFileInfo& entry) {
        if (GamePaths::isContent(dirPath)) return entry.absoluteFilePath();
        return GamePaths::join(dirPath, entry.fileName());
    };

    QFileInfoList dirEntries;
    QFileInfoList files;
    for (const QFileInfo& entry : entries) {
        if (entry.isDir()) {
            dirEntries.append(entry);
            continue;
        }
        if (!entry.isFile()) continue;
        const QString name = entry.fileName();
        if (name.endsWith(QLatin1String(".erb"), Qt::CaseInsensitive)
            || name.endsWith(QLatin1String(".erh"), Qt::CaseInsensitive)) {
            files.append(entry);
        }
    }

    const auto nameLess = [&ordinalIgnoreCaseLess, &codePointLess, this](
                              const QString& a, const QString& b) {
        return m_directoryLoadOrder != DirectoryLoadOrder::DeepFirst
                   ? codePointLess(a, b)
                   : ordinalIgnoreCaseLess(a, b);
    };
    if (m_sortWithFilename) {
        std::sort(dirEntries.begin(), dirEntries.end(),
                  [&nameLess](const QFileInfo& x, const QFileInfo& y) {
                      return nameLess(x.fileName(), y.fileName());
                  });
        std::sort(files.begin(), files.end(),
                  [&nameLess](const QFileInfo& x, const QFileInfo& y) {
                      return nameLess(x.fileName(), y.fileName());
                  });
    }

    const bool recursive = m_directoryLoadOrder != DirectoryLoadOrder::Configured
                           || m_searchSubdirectory;
    const auto appendDirectories = [&] {
        if (!recursive) return;
        for (const QFileInfo& d : dirEntries)
            out.append(collectFiles(childPath(d), depth + 1));
    };
    const auto appendFiles = [&] {
        for (const QFileInfo& fi : files)
            out.append(childPath(fi));
    };
    if (m_directoryLoadOrder != DirectoryLoadOrder::DeepFirst) {
        // ee 的 # 目录预加载仅在浅层顺序且递归启用时生效。
        // ShallowFirst 保留始终递归；Configured 遵循 SearchSubdirectory。
        if (depth == 0 && recursive) {
            const auto appendHashDirectories = [&](const QString& path, int scanDepth,
                                                    const auto& self) -> void {
                if (scanDepth > kMaxScanDepth) return;
                QDir scanDir(path);
                const QFileInfoList children = scanDir.entryInfoList(
                    QDir::Dirs | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    m_sortWithFilename ? QDir::Name : QDir::Unsorted);
                for (const QFileInfo& child : children) {
                    const QString childDir = GamePaths::isContent(path)
                                                 ? child.absoluteFilePath()
                                                 : GamePaths::join(path, child.fileName());
                    if (child.fileName().contains(QLatin1Char('#'))) {
                        out.append(collectFiles(childDir, scanDepth + 1));
                    } else {
                        self(childDir, scanDepth + 1, self);
                    }
                }
            };
            appendHashDirectories(dirPath, depth, appendHashDirectories);
        }
        appendFiles();
        appendDirectories();
        if (depth == 0) {
            // 普通递归也会遇到 # 目录；去重保留第一次出现的位置，等价于
            // ee 版 loadedFiles.Contains(file)（ErbLoader.cs:84-89）。
            QStringList unique;
            QSet<QString> seen;
            unique.reserve(out.size());
            for (const QString& file : out) {
                if (seen.contains(file)) continue;
                seen.insert(file);
                unique.append(file);
            }
            out = std::move(unique);
        }
    } else {
        appendDirectories();
        appendFiles();
    }
    return out;
}

// Shared trees retain provider order. Sort only local views, using the same
// mode-specific comparators as the standalone directory collector above.
QStringList ErbLoader::collectFiles(const DirNode& tree, int depth) const {
    QStringList out;
    if (depth > kMaxScanDepth) return out;
    bumpLoadStage(1);

    QList<const DirNode*> directories;
    QList<const DirEntry*> files;
    for (const DirNode& child : tree.subdirs) directories.append(&child);
    for (const DirEntry& file : tree.files) {
        if (file.name.endsWith(QLatin1String(".erb"), Qt::CaseInsensitive)
            || file.name.endsWith(QLatin1String(".erh"), Qt::CaseInsensitive))
            files.append(&file);
    }
    if (m_sortWithFilename) {
        const auto nameLess = [this](const auto* a, const auto* b) {
            return QString::compare(a->name, b->name,
                       m_directoryLoadOrder != DirectoryLoadOrder::DeepFirst
                           ? Qt::CaseSensitive : Qt::CaseInsensitive) < 0;
        };
        std::sort(directories.begin(), directories.end(), nameLess);
        std::sort(files.begin(), files.end(), nameLess);
    }

    const bool recursive = m_directoryLoadOrder != DirectoryLoadOrder::Configured
                           || m_searchSubdirectory;
    const auto appendDirectories = [&] {
        if (!recursive) return;
        for (const DirNode* child : directories)
            out.append(collectFiles(*child, depth + 1));
    };
    const auto appendFiles = [&] {
        for (const DirEntry* file : files) out.append(file->path);
    };
    if (m_directoryLoadOrder != DirectoryLoadOrder::DeepFirst) {
        if (depth == 0 && recursive) {
            const auto appendHashDirectories = [&](const DirNode& node, int scanDepth,
                                                    const auto& self) -> void {
                if (scanDepth > kMaxScanDepth) return;
                QList<const DirNode*> children;
                for (const DirNode& child : node.subdirs) children.append(&child);
                // The priority pass historically uses QDir::Name, independently
                // of the normal traversal comparator.
                if (m_sortWithFilename)
                    std::sort(children.begin(), children.end(), [](const auto* a, const auto* b) {
                        return a->name < b->name;
                    });
                for (const DirNode* child : children) {
                    if (child->name.contains(QLatin1Char('#')))
                        out.append(collectFiles(*child, scanDepth + 1));
                    else
                        self(*child, scanDepth + 1, self);
                }
            };
            appendHashDirectories(tree, depth, appendHashDirectories);
        }
        appendFiles();
        appendDirectories();
        if (depth == 0) {
            QStringList unique;
            QSet<QString> seen;
            unique.reserve(out.size());
            for (const QString& path : out) {
                if (seen.contains(path)) continue;
                seen.insert(path);
                unique.append(path);
            }
            out = std::move(unique);
        }
    } else {
        appendDirectories();
        appendFiles();
    }
    return out;
}

// ---------------------------------------------------------------------------
// 线程内表达式归约（只读函数类型表）
// ---------------------------------------------------------------------------
// 把一个文件的扫描结果并入总表：顺序 = 文件顺序（头文件在前）= loadScript 的
// 登记顺序；重复声明与 VariableTable::addChecked 一样 **first-wins**，
// 否则解析期类型可能与最终登记的相反。
void ErbLoader::mergeVarTypes(LoadTimeVarTypes& dest, const LoadTimeVarTypes& src) {
    for (auto it = src.globalVars.constBegin(); it != src.globalVars.constEnd(); ++it) {
        if (!dest.globalVars.contains(it.key())) dest.globalVars.insert(it.key(), it.value());
    }
    for (auto it = src.localVars.constBegin(); it != src.localVars.constEnd(); ++it) {
        QHash<QString, OperandType>& fn = dest.localVars[it.key()];
        for (auto jt = it.value().constBegin(); jt != it.value().constEnd(); ++jt) {
            if (!fn.contains(jt.key())) fn.insert(jt.key(), jt.value());
        }
    }
}


OperandType LoadTimeVarTypes::typeOf(const QString& name, const QString& scopeKey) const {
    const QString key = name.toUpper();
    if (!scopeKey.isEmpty()) {
        // 段身份文本大小写敏感（脚本名）：**不**做 toUpper。
        const auto fit = localVars.constFind(scopeKey);
        if (fit != localVars.constEnd()) {
            const auto it = fit.value().constFind(key);
            if (it != fit.value().constEnd()) return it.value();
        }
    }
    const auto git = globalVars.constFind(key);
    return git == globalVars.constEnd() ? OperandType::Unknown : git.value();
}

QSharedPointer<ExpressionNode> ErbLoader::resolveExpr(
    const QString& expr, const FunctionTypes& types,
    bool quiet, const LoadTimeVarTypes* varTypes, const QString& scope,
    bool ignoreTripleSymbols, bool foldConstants) const {
    return loadpass::parseExpressionSource(expr.trimmed(), scope,
        m_parseTable ? &m_parseTable->variableTable() : nullptr, m_constantTable,
        [&types](const QString& name) { return types.value(name.toUpper(), OperandType::Unknown); },
        [varTypes, &scope](const QString& name) {
            return varTypes ? varTypes->typeOf(name, scope) : OperandType::Unknown;
        }, quiet, ignoreTripleSymbols, foldConstants);
}

// ---------------------------------------------------------------------------
// 预扫描：一个文件 -> 预处理后的行 + 它的**唯一**一份声明扫描
// ---------------------------------------------------------------------------
// 规则与 loadScript 保持一致（判据只有 declscan::scanScript 一份）：
//   * .ERH：文件级 # 行一律是广域变量；
//   * .ERB：只有**紧跟函数标签**（中间只允许空行/注释/# 行）的 # 行才是声明，
//     否则 loadScript 会告警并忽略；
//   * `#DIM GLOBAL X` / `#GLOBAL X` / `#GLOBALS X` / `#PRIVATE X` 都是广域。
//
// 这里做的是**唯一一次**扫描：返回的 Scan 随文件数据一路传给预登记
// （preRegisterDeclarations）、装载（loadScript）与类型快照（varTypes）。
// 三者读同一个 Scan —— 不是同一份源码被扫三遍。
ScannedFile ErbLoader::scanFileDeclarations(const QString& content, bool isHeaderFile,
                                            const QString& scriptName,
                                            const QString& diagnosticName,
                                            const ErbPreprocessor& pp,
                                            LoadTimeVarTypes* varTypes) const {
    // 与 loadScript 完全同一条预处理（行连接 / SKIP / 宏展开），否则段起点
    // 下标会与最终行数组错位 —— 私有类型就查不到（同一病根的第二处）。
    //
    // 这一趟预处理的产物（行 + 告警）原样交回调用方：构建期/装载期直接消费它，
    // 所以同一份文本在这个文件上只被 process 一次（见 ScannedFile 的说明）。
    ScannedFile out;
    out.pre = pp.process(content, &out.warnings, diagnosticName);
    out.scan = declscan::scanScript(out.pre, scriptName, diagnosticName, isHeaderFile);
    declscan::Scan& scan = out.scan;
    if (!varTypes) return out;
    // 类型快照 = 「同一份声明扫描 + 同一份登记」的产物摊平：登记进临时变量表
    // 再摊平，没有第二套「哪行算声明」「哪个指令是字符串」的判定。
    VariableTable vars;
    ParseDiagnostics diagnostics;   // 声明诊断由正式登记路径给出（这里丢弃）
    declscan::registerScannedDeclarations(vars, diagnostics, nullptr, scan, m_constantTable);
    for (const VariableDecl& d : vars.declarations()) {
        if (d.scope == VarScope::Local) varTypes->localVars[d.scopeKey].insert(d.name.toUpper(), d.type);
        else varTypes->globalVars.insert(d.name.toUpper(), d.type);
    }
    return out;
}

// ---------------------------------------------------------------------------
// 声明登记（唯一的登记入口）：消费预扫描已经算好的 Scan
// ---------------------------------------------------------------------------
void ErbLoader::setDeclarationsReadyCallback(std::function<bool()> callback) {
    m_declarationsReadyCallback = std::move(callback);
}

bool ErbLoader::preRegisterDeclarations(const QStringList& files,
                                        const QHash<QString, ScannedFile>& scanned) {
    const auto generation = m_generation;
    if (m_parseTable) {
        // 本函数在 GUI 线程上跑：期间心跳定时器（也在 GUI 线程）无法触发，
        // 所以进度直接在循环里打印 —— 逐行日志是同步写的，主线程就算被占住，
        // 已经写出的行也已经进了 logcat，真机上就能看到「登记到第几个文件」。
        QElapsedTimer progressClock;
        progressClock.start();
        const int reportEvery = 200;   // 文件数：eraTW 2260 → 约 11 行
        m_parseTable->setDeclarationMacroNames(m_preprocessor.macros());
        m_parseTable->beginDeclarationPreRegistration();
        QList<const declscan::Scan*> headers;
        QList<const declscan::Scan*> scripts;
        for (const QString& f : files) {
            // 段身份 = (脚本名, 段起点行)：脚本名与 loadScript / parseOneFile 用同一个
            // scriptNameFor（相对 root 的路径）—— 扫描时已按这个身份写好，这里只读取。
            const auto it = scanned.constFind(f);
            Q_ASSERT_X(it != scanned.constEnd(), "ErbLoader::preRegisterDeclarations",
                       "预扫描结果缺失：声明登记与扫描必须来自同一次读取");
            if (it == scanned.constEnd()) continue;
            const auto& scan = it.value().scan;
            (scan.isHeaderFile ? headers : scripts).append(&scan);
        }
        m_parseTable->selectExtensions(headers + scripts);
        m_parseTable->preRegisterHeaderDeclarations(headers);
        const auto& diagnostics = m_parseTable->parseDiagnostics().all();
        if (std::any_of(diagnostics.cbegin(), diagnostics.cend(), [&](const ParseDiagnostic& d) {
                return d.effect == DiagEffect::AbortLoad && scanned.contains(d.file);
            })) return false;
        qsizetype processed = headers.size();
        for (const declscan::Scan* scan : std::as_const(scripts)) {
            for (const declscan::DeclarationSite& site : scan->declarations)
                m_parseTable->preRegisterDeclaration(site);
            ParseDiagnostics declarationDiagnostics;
            declscan::reportScanDiagnostics(declarationDiagnostics, *scan);
            m_parseTable->addParseDiagnostics(declarationDiagnostics);
            if (++processed % reportEvery == 0) {
                qInfo().noquote() << "[ErbLoader] 登记声明进行中:" << processed << "/" << files.size()
                                  << "个文件，" << progressClock.elapsed() << "ms";
            }
        }
        m_parseTable->finishDeclarationPreRegistration();
    }
    // 保留本次调用的副本：回调可重置配置，或取消并启动下一代装载。
    const auto callback = m_declarationsReadyCallback;
    const bool ok = !callback || callback();
    return generation == m_generation && !m_async.cancelled && ok;
}

// ---------------------------------------------------------------------------
// 预扫描：函数返回类型（#FUNCTION → Int，#FUNCTIONS → Str）
// ---------------------------------------------------------------------------
ErbLoader::FunctionTypes ErbLoader::scanFunctionTypes(const ErbPreprocessed& lines) const {
    FunctionTypes types;
    for (int i = 0; i < lines.size(); ++i) {
        const auto trimmed = lines.textViewAt(i).trimmed();
        if (!trimmed.startsWith(QLatin1Char('@'))) continue;
        const QString labelText = StrFormParser::stripComment(trimmed.mid(1).toString()).trimmed();
        const QString label = labelText.left(AstBuilder::labelNameEnd(labelText)).toUpper();
        if (label.isEmpty()) continue;

        OperandType returnType = OperandType::Unknown;
        for (int j = i + 1; j < lines.size(); ++j) {
            const auto dir = lines.textViewAt(j).trimmed();
            if (dir.isEmpty() || dir.startsWith(QLatin1Char(';'))) continue;
            if (!dir.startsWith(QLatin1Char('#'))) break;
            const auto token = tokenizeSharp(dir);
            if (token.keyword == SharpKeyword::Function && (!isKnown(returnType) || token.type != OperandType::Int))
                returnType = token.type;
        }
        if (isKnown(returnType) && !types.contains(label)) types.insert(label, returnType);
    }
    return types;
}

// ---------------------------------------------------------------------------
// 单文件解析（线程安全）
// ---------------------------------------------------------------------------
ParsedErbFile ErbLoader::parseOneFileReadOnly(const QString& filePath,
                                              const ParallelParseInputs& inputs,
                                              const QString& root,
                                              qint64 loadIndex) const {
    // 线程契约（可观察）：并行解析时声明必须已预登记 —— 之后的查询只读不插。
    Q_ASSERT(inputs.types != nullptr);
    Q_ASSERT(!m_parseTable || m_parseTable->declarationsPreRegistered());
    Q_ASSERT(!m_parseTable || m_parseTable->loadPhase() == EraParseTable::LoadPhase::Loading);

    const FunctionTypes& types = *inputs.types;
    const LoadTimeVarTypes* varTypes = inputs.varTypes;
    ParsedErbFile pf;
    pf.path = filePath;
    pf.scriptName = scriptNameFor(root, filePath);
    pf.loadIndex = loadIndex;
    // 预扫描的产物随行数据往后带（mergeParsedFile -> loadScript 直接消费它）：
    // 这份 Scan 是预扫描对**同一批行**扫出来的，不是对行的第二次扫描。
    pf.declScan = inputs.scanned.scan;
    pf.warnings = inputs.scanned.warnings;
    const ErbPreprocessed& source = inputs.scanned.pre;
    if (!source.isEmpty()) {
        pf.script.lines.reserve(source.size());

        // 结构化诊断出口（本文件；随后经 ParsedErbFile 汇总回灌解析表）
        QSet<QString> exprFailed;   // 同一文件的同一表达式文本只记一次
        int currentPhysicalLine = 0;
        // 当前函数作用域（#DIM/#DIMS 私有变量的类型查询要用）。与 loadScript
        // 同一规则：遇到函数标签行就切换；本行自身的归约用**切换前**的作用域
        //（标签行的实参列表不是表达式，无影响）。
        // 段身份 = (脚本名, 段起点行)：与 preRegisterDeclarations / loadScript
        // 用同一个 eravar::segmentKeyText。文件头段 = -1，也是独立身份。
        int segmentStart = -1;
        QString currentScope = eravar::segmentKeyText(pf.scriptName, segmentStart);
        const bool ignoreTriples = m_parseTable && m_parseTable->ignoreTripleSymbols();
        const AstResolver resolver = [this, &types, &pf, &exprFailed, &currentPhysicalLine,
                                     &filePath, &currentScope, varTypes, ignoreTriples](const QString& e) {
            auto ast = resolveExpr(e, types, /*quiet=*/false, varTypes, currentScope, ignoreTriples);
            if (!ast) {
                const QString key = e.trimmed();
                if (!key.isEmpty() && !exprFailed.contains(key)) {
                    exprFailed.insert(key);
                    pf.diagnostics.add(DiagSeverity::Warning, DiagCode::kExprParse,
                                       filePath, currentPhysicalLine, 1, 0,
                                       QCoreApplication::translate("ParseDiagnostics", "表达式无法归约: %1").arg(key.left(80)));
                }
            }
            return ast;
        };
        // 赋值右值的临时归约：静默（字符串左值的右值随后由 StrFormParser 接管）
        const AstResolver quietResolver = [this, &types, &currentScope, varTypes, ignoreTriples](const QString& e) {
            return resolveExpr(e, types, /*quiet*/ true, varTypes, currentScope, ignoreTriples);
        };
        // 「成品 AST」的归约器：赋值左值、`++/--` 目标、赋值右值清单（assignmentAsts）
        // 在构建期就要与收尾（loadpass::expressionAstInScope）逐节点相同，所以启用
        // 同一份常量折叠。这三类 AST 在收尾不再重解 —— 这一趟是唯一来源；
        // 构建期不是变量项的行由收尾按最终声明表兜底（只判不重建）。
        const AstResolver foldedResolver = [this, &types, &currentScope, varTypes, ignoreTriples](const QString& e) {
            return resolveExpr(e, types, /*quiet*/ true, varTypes, currentScope, ignoreTriples,
                               /*foldConstants=*/true);
        };
        for (int i = 0; i < source.size(); ++i) {
            currentPhysicalLine = source.physicalLineAt(i);
            const ScriptPosition pos(filePath, currentPhysicalLine, 1);
            // 左值「已声明类型」：取自**预扫描已登记**的变量表（#DIM/#DIMS/
            // #GLOBAL(S)/#PRIVATE 与 VARI/VARS 走同一条登记路径，系统变量由
            // VariableTable::typeOf 回退）。传入的是整个左值文本（`LOCAL:1`、
            // `CFLAG:ARG:職場`），基础变量名用 VariableTable::baseName 取 ——
            // 与收尾（applyStringAssignments/validateScriptLines）同一份实现。
            // 命中 Str 的行在构建期即编译为 StrForm；命中 Int 的行右值按表达式。
            const auto declaredType = [this, varTypes, &currentScope](const QString& lvalue) -> OperandType {
                const QString baseName = VariableTable::baseName(lvalue);
                if (m_parseTable) {
                    const OperandType t = m_parseTable->variableTable().typeOf(baseName, currentScope);
                    if (t != OperandType::Unknown) return t;
                }
                return varTypes ? varTypes->typeOf(baseName, currentScope) : OperandType::Unknown;
            };
            const QString text = source.textAt(i);
            LogicalLine line;
            if (const QString name = m_preprocessor.skippedDebugInstruction(text); !name.isEmpty()) {
                // Keep the instruction in the line stream so SIF 0 still
                // consumes this line. There is no argument AST to validate.
                line.kind = LineKind::Instruction;
                line.functionName = name;
                line.raw = text;
                line.position = pos;
                line.skipDebugExecution = true;
            } else {
                line = AstBuilder::build(text, pos, resolver, quietResolver,
                                         &pf.diagnostics, declaredType, foldedResolver, ignoreTriples,
                                         m_parseTable ? m_parseTable->variableTable().extensionSelection()
                                                      : ExtensionSelection{});
            }
            line.lineIndex = i;
            // 作用域切换在构建**之后**（与 loadScript 的顺序一致：行自身先按
            // 旧作用域归约，遇到标签行才切到新段）。@ 行属于它自己开启的新段。
            if (line.kind == LineKind::FunctionLabel) {
                segmentStart = i;
                currentScope = eravar::segmentKeyText(pf.scriptName, segmentStart);
            }
            line.segmentStart = segmentStart;
            line.scopeKey = currentScope;
            pf.script.lines.append(std::move(line));
        }
    }
    if (m_parseTable) EraParseTable::prepareScriptStructure(pf.script);
    return pf;
}

// ---------------------------------------------------------------------------
// 主线程合并
// ---------------------------------------------------------------------------
bool ErbLoader::mergeParsedFile(ParsedErbFile&& pf) {
    if (pf.scriptName.isEmpty()) {
        return false;
    }
    // Install even zero lines after a successful read. An empty replacement
    // withdraws the old file's labels, parameters and function contributions.

    // 标签登记只有一处：EraParseTable::loadScript 的 m_labelIndex
    //（裸名/大小写敏感/last-wins 的第三张表已删 —— 那是同一事实的第三份副本，
    // 口径与索引相反却因答案偶合而长期未被发现）。
    //
    // 脚本清单也只有一处：ScriptData（path + lines）。曾经在这里同步写
    // m_scriptPaths / m_scriptLineCounts 两份副本，且写入**早于** loadScript：
    // loadScript 拒收（定型后）时副本仍宣称「脚本已装」，日志的文件数
    // 与解析表的脚本数从此对不上。现在清单只从 ScriptData 派生。
    if (m_parseTable) {
        // 行数据只存一份：交给解析表（省内存）
        // 行 + 它们的声明扫描一起交给解析表：同一份源码不再被扫第二遍。
        const declscan::Scan* declScan = pf.declScan.isEmpty() ? nullptr : &pf.declScan;
        const bool loaded = m_parseTable->installScript(
            pf.scriptName, std::move(pf.script),
            pf.path.endsWith(QLatin1String(".erh"), Qt::CaseInsensitive), pf.path, declScan,
            pf.loadIndex);
        if (!loaded) {
            pf.diagnostics.add(DiagSeverity::Error, DiagCode::kArgCheck, pf.path, 1, 1, 0,
                               QCoreApplication::translate("ParseDiagnostics", "脚本装载失败"));
            m_parseTable->addParseDiagnostics(pf.diagnostics);
            return false;
        }
        if (!pf.warnings.isEmpty()) {
            m_parseTable->addParseWarnings(pf.warnings);
        }
        if (!pf.diagnostics.isEmpty()) {
            m_parseTable->addParseDiagnostics(pf.diagnostics);
        }
    } else {
        m_logicalLines.insert(pf.scriptName, pf.script.lines);
    }

    return true;
}

// ---------------------------------------------------------------------------
// 装载入口
// ---------------------------------------------------------------------------
bool ErbLoader::loadFile(const QString& filePath, const QString& root,
                         const ScannedFile* scanned, qint64 loadIndex) {
    // 产物随数据走：目录装载的预扫描已经把这同一个文件「读一次、预处理一次」
    // 过，行 + 扫描 + 告警都放在调用方手里。传进来就**不再读盘、不再预处理**
    // —— 同一份文本不会有两份副本，也不会被处理第二遍。
    // scanned == nullptr 只出现在「单文件装载」（调用方手里确实没有），那时
    // 这里读唯一的一次、预处理唯一的一次。
    QString body;
    if (!scanned) {
        auto text = readFileContent(filePath);
        if (!text) {
            reportReadFailures({filePath});
            return false;
        }
        body = std::move(*text);
    }

    ParsedErbFile pf;
    pf.scriptName = scriptNameFor(root, filePath);
    pf.path = filePath;
    pf.loadIndex = loadIndex;
    // 串行路径：复用 parseTable 缓存。构建期用的那份 Scan 写回 pf.declScan，
    // 随后 mergeParsedFile 把它交给 loadScript（构建 + 装载 = 一次扫描）。
    // 预处理也只有一个来源：buildAst 交回的 warnings 就是它那一趟 prepareLines
    // 的产物（以前为了取告警在这里把同一份文本又预处理了一遍）。
    if (m_parseTable) m_parseTable->setDeclarationMacroNames(m_preprocessor.macros());
    BuiltAst built = buildAst(body, filePath, root, &pf.diagnostics, scanned);
    pf.script.lines = std::move(built.lines);
    if (m_parseTable) EraParseTable::prepareScriptStructure(pf.script);
    pf.warnings = std::move(built.warnings);
    pf.declScan = std::move(built.scan);

    return mergeParsedFile(std::move(pf));
}

bool ErbLoader::loadDirectory(const QString& dirPath, int depth) {
    if (dirPath.isEmpty() || (m_fileSystem ? !m_fileSystem->treeDirectory(dirPath)
                                          : !QFileInfo(dirPath).isDir())) {
        qWarning() << QCoreApplication::translate("LoadWarnings", "[load] ERB 目录无效:") << dirPath;
        return false;
    }
    if (depth > kMaxScanDepth) return true;

    const QStringList allFiles = collectFiles(dirPath, depth);
    // 空目录仍是成功的空集，但也须经过声明就绪阶段（不跳过调用方的初始化）。
    if (allFiles.isEmpty()) return preRegisterDeclarations(allFiles, {});

    // 头文件（.ERH）先行：其 #DIM 为全局、#DEFINE 定义宏
    QStringList headers, scripts;
    for (const QString& f : allFiles) {
        if (f.endsWith(QLatin1String(".erh"), Qt::CaseInsensitive)) headers.append(f);
        else scripts.append(f);
    }
    const QStringList files = headers + scripts;

    // _Rename.csv（若未显式设置）
    tryAutoLoadRename(dirPath);

    // 头文件的文本在宏收集与预扫描间复用，读取失败也随结果一起保留。
    HeaderReads headerReads;
    headerReads.reserve(headers.size());
    ErbPreprocessor scanPP = m_preprocessor;
    QSet<QString> macros = scanPP.macros();
    ErbPreprocessor::MacroTable macroTable = scanPP.macroTable();
    for (const QString& h : headers) {
        auto text = readFileContent(h);
        if (text) {
            const auto definitions = ErbPreprocessor::collectMacroTable(*text);
            for (auto it = definitions.constBegin(); it != definitions.constEnd(); ++it) {
                macros.insert(it.key());
                macroTable.insert(it.key(), it.value());
            }
        }
        headerReads.insert(h, std::move(text));
    }
    scanPP.setMacros(macros);
    scanPP.setMacroTable(macroTable);

    const bool parallel = m_parallel && files.size() >= 2;
    if (parallel) applyThreadLimit();
    QElapsedTimer timer;
    timer.start();

    // 预扫描产物在登记和 AST 构建时共用。失败的读取没有 ScannedFile。
    struct FileScan {
        std::optional<ScannedFile> file;
        FunctionTypes functionTypes;
        LoadTimeVarTypes varTypes;
    };
    const auto scanOne = [pool = eravar::currentNamePool(), this, &scanPP,
                          &headerReads, &dirPath, parallel](const QString& f) {
        eravar::NamePoolScope names(pool);
        FileScan scan;
        const auto text = readForScan(f, headerReads);
        if (!text) return scan;
        const bool isHeader = headerReads.contains(f);
        scan.file = scanFileDeclarations(*text, isHeader, scriptNameFor(dirPath, f), f, scanPP,
                                         parallel && !m_parseTable ? &scan.varTypes : nullptr);
        if (parallel && !isHeader) scan.functionTypes = scanFunctionTypes(scan.file->pre);
        return scan;
    };
    QHash<QString, ScannedFile> scanned;
    scanned.reserve(files.size());
    FunctionTypes functionTypes;
    LoadTimeVarTypes varTypes;
    QStringList unreadableFiles;
    const auto collectScan = [&](const QString& file, FileScan&& scan) {
        if (!scan.file) {
            unreadableFiles.append(file);
            return;
        }
        scanned.insert(file, std::move(*scan.file));
        for (auto it = scan.functionTypes.cbegin(); it != scan.functionTypes.cend(); ++it)
            functionTypes.insert(it.key(), it.value());
        mergeVarTypes(varTypes, scan.varTypes);
    };
    if (parallel) {
        auto scans = QtConcurrent::blockingMapped(files, scanOne);
        for (qsizetype i = 0; i < scans.size(); ++i) collectScan(files.at(i), std::move(scans[i]));
    } else {
        for (const QString& f : files) collectScan(f, scanOne(f));
    }
    headerReads.clear();
    if (!unreadableFiles.isEmpty()) {
        reportReadFailures(unreadableFiles);
        return false;
    }

    const qint64 tScan = timer.elapsed();
    m_preprocessor.setMacros(macros);
    m_preprocessor.setMacroTable(macroTable);
    if (!preRegisterDeclarations(files, scanned)) return false;

    if (!parallel) {
        bool ok = true;
        for (qsizetype i = 0; i < files.size(); ++i) {
            const QString& f = files.at(i);
            const auto it = scanned.constFind(f);
            Q_ASSERT(it != scanned.constEnd());
            if (!loadFile(f, dirPath, &it.value(), i)) ok = false;
            scanned.remove(f);
        }
        qDebug() << "[load] ERB（串行）" << dirPath << ":" << files.size() << "个文件,"
                 << "脚本" << loadedFileCount() << "个";
        return ok;
    }

    qint64 tParse = 0, tMerge = 0;
    // 2) 分块并行解析 + 主线程合并（限制内存峰值）
    const int chunk = kDefaultChunkSize;
    bool ok = true;
    for (int base = 0; base < files.size(); base += chunk) {
        const QStringList slice = files.mid(base, chunk);
        QElapsedTimer pt; pt.start();
        QList<ParsedErbFile> parsed = QtConcurrent::blockingMapped(slice,
            [pool = eravar::currentNamePool(), this, &functionTypes, &varTypes, &scanned, dirPath, slice, base](const QString& f) {
                eravar::NamePoolScope names(pool);
                const auto it = scanned.constFind(f);
                Q_ASSERT(it != scanned.constEnd());
                const ParallelParseInputs inputs{&functionTypes, &varTypes, it.value()};
                return parseOneFileReadOnly(f, inputs, dirPath, base + slice.indexOf(f));
            });
        tParse += pt.elapsed();
        QElapsedTimer mt; mt.start();
        for (ParsedErbFile& pf : parsed) {
            if (!mergeParsedFile(std::move(pf))) ok = false;
        }
        tMerge += mt.elapsed();
        for (const QString& f : slice) {   // 释放本块已消费的预处理行与扫描
            scanned.remove(f);
        }
    }
    qDebug() << "[ErbLoader] files:" << files.size()
             << "scan:" << tScan << "ms  parse:" << tParse << "ms  merge:" << tMerge << "ms"
             << " threadCount:" << QThreadPool::globalInstance()->maxThreadCount();
    return ok;
}

// ---------------------------------------------------------------------------
// 异步装载：后台 prepare + 分块解析，主线程合并（不阻塞 UI）
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// 串行 AST 构建（loadFile 路径）
// ---------------------------------------------------------------------------
ErbLoader::BuiltAst ErbLoader::buildAst(const QString& content, const QString& filePath,
                                        const QString& root, ParseDiagnostics* diagnostics,
                                        const ScannedFile* scanned) {
    BuiltAst out;
    if (!m_parseTable) return out;
    const QString scriptName = scriptNameFor(root, filePath);
    const bool isHeaderFile = filePath.endsWith(QLatin1String(".erh"), Qt::CaseInsensitive);

    // 行与告警：有预扫描产物就直接用它（同一份文本不预处理第二遍）；
    // 没有（单文件装载）就在这里预处理唯一的一次，告警随 BuiltAst 原样交回。
    const ErbPreprocessed source =
        scanned ? scanned->pre : prepareLines(content, filePath, &out.warnings);
    if (scanned) out.warnings = scanned->warnings;
    QList<declscan::SourceLine> lines;
    lines.reserve(source.size());
    for (int i = 0; i < source.size(); ++i) {
        const QString text = source.textAt(i);
        lines.append({text, ScriptPosition(filePath, source.physicalLineAt(i), 1),
                      m_preprocessor.skippedDebugInstruction(text)});
    }

    // 脚本级构建的唯一入口：声明是它的**前置步骤**（先扫本脚本的 #DIM/#DIMS 与
    // VARI/VARS，再逐行构造），因此构建期不存在「左值类型未知」的赋值行 ——
    // 单文件游戏（没有跨文件预登记）走的正是这条路径。
    // scan：目录装载的预扫描结果（有就直接用）；实际用的那一份随 BuiltAst::scan
    // 交回调用方 —— loadScript 因此不再重扫同一份源码。
    declscan::BuiltScript built =
        m_parseTable->buildScriptAst(scriptName, lines, isHeaderFile, diagnostics,
                                     scanned ? &scanned->scan : nullptr);
    out.scan = std::move(built.scan);
    for (int i = 0; i < built.lines.size() && i < source.size(); ++i)
        emit parseLineReady(scriptName, source.physicalLineAt(i), source.textAt(i));
    out.lines = std::move(built.lines);
    return out;
}

// ---------------------------------------------------------------------------
// 查询
// ---------------------------------------------------------------------------
QHash<QString, QList<LogicalLine>> ErbLoader::getLoadedScripts() const {
    if (m_parseTable) {
        QHash<QString, QList<LogicalLine>> out;
        for (const QString& name : m_parseTable->scriptNames()) {
            if (const ScriptData* sd = m_parseTable->script(name)) {
                out.insert(name, sd->lines);
            }
        }
        return out;
    }
    return m_logicalLines;
}

bool ErbLoader::scriptExists(const QString& scriptName) const {
    if (m_parseTable && m_parseTable->scriptNames().contains(scriptName)) return true;
    return m_logicalLines.contains(scriptName);
}

QString ErbLoader::resolveScriptName(const QString& scriptName) const {
    if (m_parseTable) {
        if (m_parseTable->script(scriptName)) return scriptName;
        const QString lowerName = scriptName.toLower();
        for (const QString& name : m_parseTable->scriptNames()) {
            if (name.toLower() == lowerName) return name;
        }
        return QString();
    }
    if (m_logicalLines.contains(scriptName)) return scriptName;
    const QString lowerName = scriptName.toLower();
    for (auto it = m_logicalLines.constBegin(); it != m_logicalLines.constEnd(); ++it) {
        if (it.key().toLower() == lowerName) return it.key();
    }
    return QString();
}

QHash<QString, QList<LogicalLine>> ErbLoader::getLoadedScriptsCI() const {
    QHash<QString, QList<LogicalLine>> result;
    for (auto it = m_logicalLines.constBegin(); it != m_logicalLines.constEnd(); ++it) {
        result.insert(it.key().toLower(), it.value());
    }
    return result;
}

QList<LogicalLine> ErbLoader::getLogicalLines(const QString& scriptName) {
    if (m_parseTable) {
        if (const ScriptData* sd = m_parseTable->script(scriptName)) return sd->lines;
        return QList<LogicalLine>();
    }
    return m_logicalLines.value(scriptName, QList<LogicalLine>());
}

QList<LogicalLine> ErbLoader::getLogicalLinesCI(const QString& scriptName) {
    if (m_parseTable) {
        if (const ScriptData* sd = m_parseTable->script(scriptName)) return sd->lines;
        const QString lowerName = scriptName.toLower();
        for (const QString& name : m_parseTable->scriptNames()) {
            if (name.toLower() == lowerName) {
                if (const ScriptData* sd = m_parseTable->script(name)) return sd->lines;
            }
        }
        return QList<LogicalLine>();
    }
    if (m_logicalLines.contains(scriptName)) return m_logicalLines.value(scriptName);
    const QString lowerName = scriptName.toLower();
    for (auto it = m_logicalLines.constBegin(); it != m_logicalLines.constEnd(); ++it) {
        if (it.key().toLower() == lowerName) return it.value();
    }
    return QList<LogicalLine>();
}

int ErbLoader::getScriptLineCount(const QString& scriptName) const {
    // 行数只有一个来源：ScriptData::lines.size()（无解析表时 = 行存储条目数）。
    if (m_parseTable) return m_parseTable->scriptLineCount(scriptName);
    return m_logicalLines.value(scriptName).size();
}

QString ErbLoader::getScriptPath(const QString& scriptName) const {
    if (m_parseTable) return m_parseTable->scriptPath(scriptName);
    // 独立装载器没有 ScriptData：路径取自行上的文件身份（buildAst 把 filePath
    // 逐行写进 position.filename），不另存一份「脚本名 -> 路径」。
    const auto it = m_logicalLines.constFind(scriptName);
    if (it == m_logicalLines.constEnd() || it.value().isEmpty()) return QString();
    return it.value().first().position.filename;
}

int ErbLoader::loadedFileCount() const {
    if (m_parseTable) return m_parseTable->scriptCount();
    return m_logicalLines.size();
}
