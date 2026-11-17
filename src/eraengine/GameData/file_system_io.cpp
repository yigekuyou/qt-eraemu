#include "game_paths.h"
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
#include "file_system_io.h"
#ifdef Q_OS_ANDROID
#include "android_saf_paths.h"
#endif
#include <QFileInfo>
#include <QDir>
#include <QRegularExpression>
#include <functional>
#include <QMutex>
#include <QMutexLocker>
#include <QSet>
#include <QUrl>
#include <algorithm>

FileSystem::FileSystem(QObject *parent)
    : QObject(parent)
{
    m_rootDir = QString();
    m_lastError = QString();
}

namespace {
QString localPath(QString path)
{
    path = GamePaths::normalize(path);
    path.replace(u'\\', u'/');
    return QDir::cleanPath(path);
}

template<class Entries>
const typename Entries::value_type* namedEntry(const Entries& entries, const QString& name)
{
    const typename Entries::value_type* folded = nullptr;
    for (const auto& entry : entries) {
        if (entry.name == name) return &entry;
        if (entry.name.compare(name, Qt::CaseInsensitive) == 0
            && (!folded || entry.name < folded->name)) folded = &entry;
    }
    return folded;
}

const DirNode* findTreeDir(const DirNode& root, const QStringList& parts)
{
    const DirNode* node = &root;
    for (const QString& part : parts) {
        node = namedEntry(node->subdirs, part);
        if (!node) return nullptr;
    }
    return node;
}

bool matchesFile(const QString& name, const QStringList& filters)
{
    for (const QString& filter : filters) {
        if (filter.isEmpty()) continue;
        if (filter.contains(u'*') || filter.contains(u'?')) {
            const QRegularExpression pattern(QRegularExpression::wildcardToRegularExpression(filter),
                                              QRegularExpression::CaseInsensitiveOption);
            if (pattern.match(name).hasMatch()) return true;
        } else if (filter.startsWith(u'.')) {
            if (name.endsWith(filter, Qt::CaseInsensitive)) return true;
        } else if (name.compare(filter, Qt::CaseInsensitive) == 0) return true;
    }
    return false;
}
} // namespace

void FileSystem::setRootDir(const QString& rootDir)
{
    const QString root = rootDir.isEmpty() ? QString() :
        (GamePaths::isContent(rootDir) ? rootDir : resolvePathCase(localPath(rootDir)));
    setRootTree(root.isEmpty() ? DirNode{} : collectTree(root));
}

void FileSystem::setRootTree(DirNode tree)
{
    QWriteLocker lock(&m_treeLock);
    m_rootDir = tree.path;
    m_rootTree = std::move(tree);
    m_rootTreeValid = !m_rootDir.isEmpty();
    m_treePaths.clear();
    const auto index = [&](const auto& self, const DirNode& node, const QString& relative) -> void {
        m_treePaths.insert(node.path, relative);
        const QString prefix = relative.isEmpty() ? QString() : relative + u'/';
        for (const auto& file : node.files) m_treePaths.insert(file.path, prefix + file.name);
        for (const auto& child : node.subdirs) self(self, child, prefix + child.name);
    };
    if (m_rootTreeValid) index(index, m_rootTree, QString());
}

QString FileSystem::treeRelativePath(const QString& path, bool* underRoot) const
{
    *underRoot = false;
    if (!m_rootTreeValid) return {};
    const auto indexed = m_treePaths.constFind(path);
    if (indexed != m_treePaths.cend()) {
        *underRoot = true;
        return indexed.value();
    }
    if (GamePaths::isContent(path)) {
        // Only appended child names of a known directory are interpretable.
        // Never decode or split the provider's opaque document identifier.
        QString parent;
        QString logical;
        for (auto it = m_treePaths.cbegin(); it != m_treePaths.cend(); ++it) {
            if (path.startsWith(it.key() + u'/') && it.key().size() > parent.size()
                && findTreeDir(m_rootTree, it.value().split(u'/', Qt::SkipEmptyParts))) {
                parent = it.key();
                logical = it.value();
            }
        }
        if (parent.isEmpty()) return {};
        QStringList components;
        for (const QString& part : path.mid(parent.size() + 1).split(u'/', Qt::SkipEmptyParts)) {
            const QString name = QUrl::fromPercentEncoding(part.toUtf8());
            if (name == QLatin1String("..") || name.contains(u'/') || name.contains(u'\\')) return {};
            if (name != QLatin1String(".")) components.append(name);
        }
        *underRoot = true;
        return (logical.isEmpty() ? QString() : logical + u'/') + components.join(u'/');
    }
    QString relative = localPath(path);
    if (QDir::isAbsolutePath(relative)) {
        if (GamePaths::isContent(m_rootDir)) return {};
        if (relative.compare(m_rootDir, Qt::CaseInsensitive) == 0) relative.clear();
        else {
            const QString prefix = m_rootDir.endsWith(u'/') ? m_rootDir : m_rootDir + u'/';
            if (!relative.startsWith(prefix, Qt::CaseInsensitive)) return {};
            relative = relative.mid(prefix.size());
        }
    }
    if (relative == QLatin1String(".")) relative.clear();
    if (relative == QLatin1String("..") || relative.startsWith(QLatin1String("../"))) return {};
    *underRoot = true;
    return relative;
}

const DirNode* FileSystem::treeDirectory(const QString& path) const
{
    if (path.isEmpty()) return nullptr;
    bool underRoot = false;
    const QString relative = treeRelativePath(path, &underRoot);
    return underRoot ? findTreeDir(m_rootTree, relative.split(u'/', Qt::SkipEmptyParts)) : nullptr;
}

QString FileSystem::resolveFromTree(const QString& path) const
{
    QReadLocker lock(&m_treeLock);
    bool underRoot = false;
    const QString relative = treeRelativePath(path, &underRoot);
    if (!underRoot) return {};
    QStringList parts = relative.split(u'/', Qt::SkipEmptyParts);
    if (parts.isEmpty()) return m_rootDir;
    const QString name = parts.takeLast();
    const DirNode* parent = findTreeDir(m_rootTree, parts);
    if (!parent) return {};
    // Prefer an exact entry across both kinds before folded lookup.
    for (const auto& file : parent->files) if (file.name == name) return file.path;
    for (const auto& dir : parent->subdirs) if (dir.name == name) return dir.path;
    if (const auto* file = namedEntry(parent->files, name)) return file->path;
    if (const auto* dir = namedEntry(parent->subdirs, name)) return dir->path;
    return {};
}

QString FileSystem::resolvePath(const QString& path) const
{
    if (path.isEmpty()) return {};
    bool underRoot = false;
    {
        QReadLocker lock(&m_treeLock);
        treeRelativePath(path, &underRoot);
    }
    if (underRoot) return resolveFromTree(path);
    if (GamePaths::isContent(path)) return m_rootTreeValid ? QString() : path;
    const QString actual = resolvePathCase(localPath(path));
    return QFileInfo::exists(actual) ? actual : QString();
}

QString FileSystem::resolveRelativePath(const QString& base, const QString& path) const
{
    if (path.isEmpty()) return resolvePath(base);
    if (GamePaths::isContent(path) || QDir::isAbsolutePath(localPath(path))) return resolvePath(path);
    bool underRoot = false;
    QString relative;
    {
        QReadLocker lock(&m_treeLock);
        relative = treeRelativePath(base, &underRoot);
    }
    if (underRoot) return resolveFromTree(localPath((relative.isEmpty() ? QString() : relative + u'/') + localPath(path)));
    return resolvePath(GamePaths::join(base, localPath(path)));
}

QString FileSystem::pathForWrite(const QString& path) const
{
    if (path.isEmpty()) return {};
    if (const QString existing = resolveFromTree(path); !existing.isEmpty()) return existing;
    QReadLocker lock(&m_treeLock);
    bool underRoot = false;
    const QString relative = treeRelativePath(path, &underRoot);
    if (!underRoot) return GamePaths::isContent(path) ? path : resolvePathCase(localPath(path));
    QString result = m_rootDir;
    const DirNode* node = &m_rootTree;
    const QStringList parts = relative.split(u'/', Qt::SkipEmptyParts);
    for (const QString& part : parts) {
        const DirNode* child = node ? namedEntry(node->subdirs, part) : nullptr;
        if (child) result = child->path;
        else result = GamePaths::join(result, part);
        node = child;
    }
    return result;
}

void FileSystem::recordFile(const QString& path)
{
    recordPath(path, false);
}

void FileSystem::recordPath(const QString& path, bool directory)
{
    if (path.isEmpty()) return;
    QWriteLocker lock(&m_treeLock);
    bool underRoot = false;
    const QString relative = treeRelativePath(path, &underRoot);
    if (!underRoot) return;
    QStringList parts = relative.split(u'/', Qt::SkipEmptyParts);
    if (parts.isEmpty()) return;
    const QString leaf = directory ? QString() : parts.takeLast();
    DirNode* node = &m_rootTree;
    QString logical;
    for (const QString& part : parts) {
        const auto* found = namedEntry(node->subdirs, part);
        if (found) node = &node->subdirs[found - node->subdirs.constData()];
        else {
            DirNode child;
            child.name = part;
            child.path = GamePaths::join(node->path, part);
            node->subdirs.append(std::move(child));
            node = &node->subdirs.last();
        }
        logical += (logical.isEmpty() ? QString() : QStringLiteral("/")) + node->name;
        m_treePaths.insert(node->path, logical);
    }
    if (directory) return;
    const QString actual = GamePaths::isContent(path) ? path : QDir(node->path).filePath(leaf);
    for (auto& file : node->files) {
        if (file.name == leaf) return;
    }
    node->files.append({leaf, actual});
    m_treePaths.insert(actual, (logical.isEmpty() ? QString() : logical + u'/') + leaf);
}

void FileSystem::removeRecordedPath(const QString& path)
{
    QWriteLocker lock(&m_treeLock);
    bool underRoot = false;
    const QString relative = treeRelativePath(path, &underRoot);
    if (!underRoot || relative.isEmpty()) return;
    QStringList parts = relative.split(u'/', Qt::SkipEmptyParts);
    const QString leaf = parts.takeLast();
    const DirNode* found = findTreeDir(m_rootTree, parts);
    if (!found) return;
    DirNode* parent = const_cast<DirNode*>(found);
    for (qsizetype i = 0; i < parent->files.size(); ++i) {
        if (parent->files.at(i).path == path) {
            m_treePaths.remove(path);
            parent->files.removeAt(i);
            return;
        }
    }
    for (qsizetype i = 0; i < parent->subdirs.size(); ++i) {
        if (parent->subdirs.at(i).name != leaf) continue;
        const QString prefix = relative + u'/';
        for (auto it = m_treePaths.begin(); it != m_treePaths.end();) {
            if (it.value() == relative || it.value().startsWith(prefix)) it = m_treePaths.erase(it);
            else ++it;
        }
        parent->subdirs.removeAt(i);
        return;
    }
}

QStringList FileSystem::listFilesFromTreePath(const QString& dirPath,
                                              const QStringList& suffixes,
                                              bool recursive) const
{
    QReadLocker lock(&m_treeLock);
    const DirNode* node = treeDirectory(dirPath);
    return node ? listFilesFromTree(*node, suffixes, recursive) : QStringList{};
}

QString FileSystem::getRootDir() const
{
    return m_rootDir;
}

QString FileSystem::findActualDir(const QString& basePath, const QString& targetName)
{
    QDir dir(basePath);
    if (QFileInfo::exists(dir.filePath(targetName))) return targetName;
    const QStringList entries = dir.entryList(
        QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString& entry : entries) {
        if (entry.compare(targetName, Qt::CaseInsensitive) == 0) return entry;
    }
    return targetName;
}

QString FileSystem::resolveSubDir(const QString& basePath, const QString& name) const
{
    if (m_rootTreeValid) {
        const QString path = resolveRelativePath(basePath, name);
        return treeDirectory(path) ? path : QString();
    }
    const QString actual = getPathWithActualCase(basePath, name);
    return QFileInfo(actual).isDir() ? actual : QString();
}

QString FileSystem::resolveSubDir(const QString& basePath, const QStringList& names) const
{
    for (const QString& n : names) {
        const QString p = resolveSubDir(basePath, n);
        if (!p.isEmpty()) return p;
    }
    return QString();
}

QStringList FileSystem::listFiles(const QString& dirPath, const QStringList& suffixes,
                                  bool recursive) const
{
    bool underRoot = false;
    {
        QReadLocker lock(&m_treeLock);
        treeRelativePath(dirPath, &underRoot);
    }
    if (underRoot) return listFilesFromTreePath(dirPath, suffixes, recursive);
    if (dirPath.isEmpty()) return {};
    return listFilesFromTree(collectTree(resolvePathCase(dirPath)), suffixes, recursive);
}

QString FileSystem::getPathWithActualCase(const QString& basePath, const QString& targetPath)
{
    return resolvePathCase(GamePaths::join(basePath, targetPath));
}

// ---------------------------------------------------------------------------
// 路径树：预扫描一次的目录清单快照（见 file_system_io.h 的 DirNode 注释）。
// 每个目录只做一次 AllEntries listing，文件/子目录在内存里分拣 ——
// 同 ErbLoader::collectFiles / loadCharaDirectory 的教训：一次列举就是
// 一整趟 provider 往返（对 content://）或一次系统调用（本地），分
// 「文件一次 + 目录一次」会让每个目录白跑一趟。
DirNode FileSystem::collectTree(const QString& dirPath, const TreeScanProgress& onProgress)
{
    // 构建过程中只传递值和引用，不保存 QVector/ QList 元素地址。
    // 旧的按层并行版本把子节点地址放进下一层队列；节点容器移动或重分配
    // 后地址失效，返回树在遍历时会出现随机递归和段错误。SAF 的正确性
    // 首先要求这棵预加载树是稳定快照；provider 访问也由这里集中完成。
    int done = 0;
    QSet<QString> ancestors;
    std::function<DirNode(const QString&, const QString&)> build =
        [&](const QString& path, const QString& name) {
            DirNode node;
            node.name = name;
            node.path = path;
            const QString identity = GamePaths::isContent(path) ? path : QFileInfo(path).canonicalFilePath();
            if (ancestors.contains(identity)) return node;
            ancestors.insert(identity);
#ifdef Q_OS_ANDROID
            QList<SafDirectoryEntry> children;
            if (GamePaths::isContent(path) && AndroidSafPaths::listDirectory(path, children)) {
                for (const auto& child : children) {
                    if (child.directory)
                        node.subdirs.append(build(child.path, child.name));
                    else
                        node.files.append({child.name, child.path});
                }
                ancestors.remove(identity);
                ++done;
                if (onProgress) onProgress(done, done + node.subdirs.size());
                return node;
            }
#endif
            const QFileInfoList entries = QDir(path).entryInfoList(
                QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                QDir::Unsorted);
            for (const QFileInfo& entry : entries) {
                if (entry.isDir()) {
                    node.subdirs.append(build(entry.absoluteFilePath(), entry.fileName()));
                } else if (entry.isFile()) {
                    node.files.append({entry.fileName(), entry.absoluteFilePath()});
                }
            }
            ancestors.remove(identity);
            ++done;
            if (onProgress) onProgress(done, done + node.subdirs.size());
            return node;
        };
    return build(dirPath, QString());
}

// 纯内存查树：与 FileSystem::listFiles 相同的后缀匹配器（允许 "*.csv"/".csv"
// 两种写法、大小写不敏感），但匹配 DirEntry::name、返回 DirEntry::path，
// 全程零 provider 往返。
QStringList FileSystem::listFilesFromTree(const DirNode& root,
                                         const QStringList& suffixes,
                                         bool recursive,
                                         DirectoryLoadMode order)
{
    QStringList out;
    const std::function<void(const DirNode&)> walk = [&](const DirNode& n) {
        const auto appendDirectories = [&] {
            if (!recursive) return;
            QList<const DirNode*> children;
            for (const auto& child : n.subdirs) children.append(&child);
            std::sort(children.begin(), children.end(), [](const auto* a, const auto* b) {
                return a->name < b->name;
            });
            for (const auto* sub : children) walk(*sub);
        };
        if (order == DirectoryLoadMode::DeepFirst) appendDirectories();
        auto files = n.files;
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
        for (const DirEntry& f : files)
            if (matchesFile(f.name, suffixes)) out.append(f.path);
        if (order != DirectoryLoadMode::DeepFirst) appendDirectories();
    };
    walk(root);
    return out;
}


QString FileSystem::resolvePathCase(const QString& path)
{
    if (path.isEmpty() || GamePaths::isContent(path)) return path;
    const QFileInfo info(localPath(path));
    if (info.exists()) return info.absoluteFilePath();
    // Resolve parents without assuming a Unix root: QFileInfo retains Windows
    // drive roots and UNC shares. Stop when the parent no longer changes.
    const QString absolute = info.absoluteFilePath();
    const QString parent = info.absolutePath();
    if (parent == absolute || info.fileName().isEmpty()) return absolute;
    const QString actualParent = resolvePathCase(parent);
    return QDir(actualParent).filePath(findActualDir(actualParent, info.fileName()));
}

IoResult FileSystem::readFile(const QString& filePath, QString& content)
{
    if (!validateFilePath(filePath)) {
        return IoResult(false, QString("Invalid file path: %1").arg(filePath));
    }
    
    QFile file(resolvePath(filePath));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        m_lastError = QString("Failed to open file: %1").arg(file.errorString());
        return IoResult(false, m_lastError);
    }
    
    QTextStream in(&file);
    content = in.readAll();
    file.close();
    
    return IoResult(true, QString("Successfully read file: %1").arg(filePath), content.size());
}

IoResult FileSystem::writeFile(const QString& filePath, const QString& content)
{
    if (!validateFilePath(filePath)) {
        return IoResult(false, QString("Invalid file path: %1").arg(filePath));
    }
    
    QFile file(pathForWrite(filePath));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        m_lastError = QString("Failed to write file: %1").arg(file.errorString());
        return IoResult(false, m_lastError);
    }
    
    QTextStream out(&file);
    out << content;
    out.flush();
    if (out.status() != QTextStream::Ok || !file.flush()) return IoResult(false, file.errorString());
    const QString actual = file.fileName();
    file.close();
    recordFile(actual);
    
    return IoResult(true, QString("Successfully wrote file: %1").arg(filePath), content.size());
}

IoResult FileSystem::appendFile(const QString& filePath, const QString& content)
{
    if (!validateFilePath(filePath)) {
        return IoResult(false, QString("Invalid file path: %1").arg(filePath));
    }
    
    QFile file(pathForWrite(filePath));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Append)) {
        m_lastError = QString("Failed to append to file: %1").arg(file.errorString());
        return IoResult(false, m_lastError);
    }
    
    QTextStream out(&file);
    out << content;
    out.flush();
    if (out.status() != QTextStream::Ok || !file.flush()) return IoResult(false, file.errorString());
    const QString actual = file.fileName();
    file.close();
    recordFile(actual);
    
    return IoResult(true, QString("Successfully appended to file: %1").arg(filePath), content.size());
}

bool FileSystem::createDirectory(const QString& dirPath)
{
    if (!validateDirectoryPath(dirPath)) {
        m_lastError = QString("Invalid directory path: %1").arg(dirPath);
        return false;
    }
    
    const QString actual = pathForWrite(dirPath);
    if (actual.isEmpty() || !QDir().mkpath(actual)) return false;
    recordPath(actual, true);
    return true;
}

bool FileSystem::deleteDirectory(const QString& dirPath)
{
    if (!validateDirectoryPath(dirPath)) {
        m_lastError = QString("Invalid directory path: %1").arg(dirPath);
        return false;
    }
    
    const QString actual = resolvePath(dirPath);
    if (actual.isEmpty() || !QDir(actual).removeRecursively()) return false;
    removeRecordedPath(actual);
    return true;
}

QStringList FileSystem::listDirectory(const QString& dirPath)
{
    if (!validateDirectoryPath(dirPath)) {
        return QStringList();
    }
    
    {
        QReadLocker lock(&m_treeLock);
        bool underRoot = false;
        treeRelativePath(dirPath, &underRoot);
        if (underRoot) {
            const DirNode* node = treeDirectory(dirPath);
            QStringList names;
            if (node) {
                for (const auto& file : node->files) names.append(file.name);
                for (const auto& child : node->subdirs) names.append(child.name);
            }
            names.sort();
            return names;
        }
    }
    const QString actual = resolvePath(dirPath);
    return actual.isEmpty() ? QStringList{} : QDir(actual).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
}

bool FileSystem::directoryExists(const QString& dirPath) const
{
    const QString actual = resolvePath(dirPath);
    if (actual.isEmpty()) return false;
    if (m_rootTreeValid && treeDirectory(actual)) return true;
    return QFileInfo(actual).isDir();
}

bool FileSystem::fileExists(const QString& filePath) const
{
    const QString actual = resolvePath(filePath);
    if (actual.isEmpty()) return false;
    bool underRoot = false;
    {
        QReadLocker lock(&m_treeLock);
        treeRelativePath(actual, &underRoot);
        if (underRoot) return treeDirectory(actual) == nullptr;
    }
    return QFileInfo(actual).isFile();
}

qint64 FileSystem::getFileSize(const QString& filePath) const
{
    QFileInfo fileInfo(resolvePath(filePath));
    return fileInfo.size();
}

QString FileSystem::getFileExtension(const QString& filePath) const
{
    QFileInfo fileInfo(filePath);
    return fileInfo.suffix();
}

QString FileSystem::getFileName(const QString& filePath) const
{
    QFileInfo fileInfo(filePath);
    return fileInfo.fileName();
}

QString FileSystem::normalizePath(const QString& path) const
{
    return pathForWrite(path);
}

QString FileSystem::getDirectoryPath(const QString& filePath) const
{
    // SAF documents have opaque IDs and no portable parent URI. Callers must
    // retain the directory used to enumerate the document instead.
    if (GamePaths::isContent(filePath)) return {};
    QFileInfo fileInfo(filePath);
    return fileInfo.absolutePath();
}

QString FileSystem::combinePath(const QString& basePath, const QString& relativePath) const
{
    if (const QString existing = resolveRelativePath(basePath, relativePath); !existing.isEmpty()) return existing;
    return pathForWrite(GamePaths::join(basePath, relativePath));
}

IoResult FileSystem::readTextFile(const QString& filePath, QString& content)
{
    return readFile(filePath, content);
}

IoResult FileSystem::writeTextFile(const QString& filePath, const QString& content)
{
    return writeFile(filePath, content);
}

IoResult FileSystem::readBinaryFile(const QString& filePath, QByteArray& content)
{
    if (!validateFilePath(filePath)) {
        return IoResult(false, QString("Invalid file path: %1").arg(filePath));
    }
    
    QFile file(resolvePath(filePath));
    if (!file.open(QIODevice::ReadOnly)) {
        m_lastError = QString("Failed to read binary file: %1").arg(file.errorString());
        return IoResult(false, m_lastError);
    }
    
    content = file.readAll();
    file.close();
    
    return IoResult(true, QString("Successfully read binary file: %1").arg(filePath), content.size());
}

IoResult FileSystem::writeBinaryFile(const QString& filePath, const QByteArray& content)
{
    if (!validateFilePath(filePath)) {
        return IoResult(false, QString("Invalid file path: %1").arg(filePath));
    }
    
    QFile file(pathForWrite(filePath));
    if (!file.open(QIODevice::WriteOnly)) {
        m_lastError = QString("Failed to write binary file: %1").arg(file.errorString());
        return IoResult(false, m_lastError);
    }
    
    if (file.write(content) != content.size() || !file.flush()) return IoResult(false, file.errorString());
    const QString actual = file.fileName();
    file.close();
    recordFile(actual);
    
    return IoResult(true, QString("Successfully wrote binary file: %1").arg(filePath), content.size());
}

QString FileSystem::lastError() const
{
    return m_lastError;
}

void FileSystem::clearError()
{
    m_lastError = QString();
}

bool FileSystem::validateFilePath(const QString& filePath) const
{
    if (filePath.isEmpty()) {
        return false;
    }
    
    // Simple validation - check for dangerous patterns
    QRegularExpression re(R"([<>'"])");
    return !re.match(filePath).hasMatch();
}

bool FileSystem::validateDirectoryPath(const QString& dirPath) const
{
    if (dirPath.isEmpty()) {
        return false;
    }
    
    // Simple validation
    QRegularExpression re(R"([<>'"])");
    return !re.match(dirPath).hasMatch();
}

LexicalAnalyzer::LexicalAnalyzer(QObject *parent)
    : QObject(parent)
{
    initializeKeywords();
}

void LexicalAnalyzer::initializeKeywords()
{
    // Initialize common keywords
    m_keywords["IF"] = Keyword;
    m_keywords["ELSE"] = Keyword;
    m_keywords["ENDIF"] = Keyword;
    m_keywords["FOR"] = Keyword;
    m_keywords["WHILE"] = Keyword;
    m_keywords["GOTO"] = Keyword;
    m_keywords["CALL"] = Keyword;
    m_keywords["RETURN"] = Keyword;
    m_keywords["SET"] = Keyword;
    m_keywords["PRINT"] = Keyword;
    m_keywords["INPUT"] = Keyword;
    m_keywords["FUNCTION"] = Keyword;
    m_keywords["ENDFUNCTION"] = Keyword;
}

QStringList LexicalAnalyzer::tokenize(const QString& input)
{
    QStringList tokens;
    QString currentToken;
    bool inString = false;
    
    for (int i = 0; i < input.length(); ++i) {
        QChar ch = input[i];
        
        if (ch == '"') {
            inString = !inString;
            currentToken += ch;
            if (!inString) {
                tokens.append(currentToken);
                currentToken.clear();
            }
        } else if (inString || !ch.isSpace()) {
            currentToken += ch;
        } else if (!currentToken.isEmpty()) {
            tokens.append(currentToken);
            currentToken.clear();
        }
    }
    
    if (!currentToken.isEmpty()) {
        tokens.append(currentToken);
    }
    
    return tokens;
}

QStringList LexicalAnalyzer::tokenizeFile(const QString& filePath)
{
    QString content;
    FileSystem fs;
    IoResult result = fs.readFile(filePath, content);
    
    if (!result.success) {
        return QStringList();
    }
    
    return tokenize(content);
}

QList<LexicalAnalyzer::Token> LexicalAnalyzer::analyzeTokens(const QString& input)
{
    QList<Token> tokens;
    QStringList rawTokens = tokenize(input);
    int line = 1;
    int column = 0;
    
    for (const QString& rawToken : rawTokens) {
        TokenType type = getTokenType(rawToken);
        tokens.append(Token(type, rawToken, line, column));
        column += rawToken.length() + 1; // +1 for space
    }
    
    return tokens;
}

QList<LexicalAnalyzer::Token> LexicalAnalyzer::analyzeFile(const QString& filePath)
{
    QString content;
    FileSystem fs;
    IoResult result = fs.readFile(filePath, content);
    
    if (!result.success) {
        return QList<Token>();
    }
    
    return analyzeTokens(content);
}

LexicalAnalyzer::TokenType LexicalAnalyzer::getTokenType(const QString& value) const
{
    if (m_keywords.contains(value.toUpper())) {
        return m_keywords[value.toUpper()];
    }
    
    if (value.startsWith('"') && value.endsWith('"')) {
        return StringLiteral;
    }
    
    if (value.contains(QRegularExpression(R"(\d+)")) && !value.contains(QRegularExpression(R"([a-zA-Z])"))) {
        return Number;
    }
    
    if (value.contains(QRegularExpression(R"([a-zA-Z_][a-zA-Z0-9_]*)"))) {
        return Identifier;
    }
    
    return Unknown;
}

BinaryIo::BinaryIo(QObject *parent)
    : QObject(parent)
{
}

IoResult BinaryIo::readBinary(const QString& filePath, QByteArray& data)
{
    QFile file(FileSystem::resolvePathCase(filePath));
    if (!file.open(QIODevice::ReadOnly)) {
        return IoResult(false, QString("Failed to read binary file: %1").arg(file.errorString()));
    }
    
    data = file.readAll();
    file.close();
    
    return IoResult(true, QString("Successfully read binary file: %1").arg(filePath), data.size());
}

quint8 BinaryIo::readByte(const QByteArray& data, int offset)
{
    if (offset >= 0 && offset < data.size()) {
        return static_cast<quint8>(data[offset]);
    }
    return 0;
}

quint16 BinaryIo::readUInt16(const QByteArray& data, int offset)
{
    if (offset + 1 < data.size()) {
        quint16 value = 0;
        value |= (static_cast<quint8>(data[offset]) << 8);
        value |= static_cast<quint8>(data[offset + 1]);
        return value;
    }
    return 0;
}

quint32 BinaryIo::readUInt32(const QByteArray& data, int offset)
{
    if (offset + 3 < data.size()) {
        quint32 value = 0;
        value |= (static_cast<quint32>(static_cast<quint8>(data[offset])) << 24);
        value |= (static_cast<quint32>(static_cast<quint8>(data[offset + 1])) << 16);
        value |= (static_cast<quint32>(static_cast<quint8>(data[offset + 2])) << 8);
        value |= static_cast<quint32>(static_cast<quint8>(data[offset + 3]));
        return value;
    }
    return 0;
}

qint32 BinaryIo::readInt32(const QByteArray& data, int offset)
{
    if (offset + 3 < data.size()) {
        qint32 value = 0;
        value |= (static_cast<qint32>(static_cast<quint8>(data[offset])) << 24);
        value |= (static_cast<qint32>(static_cast<quint8>(data[offset + 1])) << 16);
        value |= (static_cast<qint32>(static_cast<quint8>(data[offset + 2])) << 8);
        value |= static_cast<qint32>(static_cast<quint8>(data[offset + 3]));
        return value;
    }
    return 0;
}

IoResult BinaryIo::writeBinary(const QString& filePath, const QByteArray& data)
{
    QFile file(FileSystem::resolvePathCase(filePath));
    if (!file.open(QIODevice::WriteOnly)) {
        return IoResult(false, QString("Failed to write binary file: %1").arg(file.errorString()));
    }
    
    file.write(data);
    file.close();
    
    return IoResult(true, QString("Successfully wrote binary file: %1").arg(filePath), data.size());
}

QByteArray BinaryIo::writeByte(quint8 value)
{
    QByteArray data;
    data.append(static_cast<char>(value));
    return data;
}

QByteArray BinaryIo::writeUInt16(quint16 value)
{
    QByteArray data;
    data.append(static_cast<char>(value >> 8));
    data.append(static_cast<char>(value & 0xFF));
    return data;
}

QByteArray BinaryIo::writeUInt32(quint32 value)
{
    QByteArray data;
    data.append(static_cast<char>(value >> 24));
    data.append(static_cast<char>((value >> 16) & 0xFF));
    data.append(static_cast<char>((value >> 8) & 0xFF));
    data.append(static_cast<char>(value & 0xFF));
    return data;
}

QString FileSystem::getConfigPath(const QString& basePath, const QString& configName) const
{
    // 对齐 C#：配置文件（_default.config / _fixed.config / _Rename.csv / _Replace.csv）
    // 位于 CSV 目录内
    const QString csvDir = resolveSubDir(basePath, QStringList{"CSV", "csv"});
    if (csvDir.isEmpty()) {
        return QString();
    }
    return resolveRelativePath(csvDir, configName);
}
