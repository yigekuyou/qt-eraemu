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
// fork_extension.cpp —— EM / Emuera.NET fork 扩展（「仿照语义」自研实现）
//
// 本文件：共享工具（ref 数组输出） + MAP_* + ENUM* + CALLSHARP
//         + registerForkExtensions（并转交 fork_xml / fork_datatable）。
//
// 语义来源（逐条对齐；不读 C# 也能照 test/data/functions/*.md 验收）：
//   emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs
//   emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs（methodList）
//   emuera.em/Emuera/Runtime/Utils/PluginSystem/*（CALLSHARP / IPluginMethod）
//
// 「仿照语义」的含义：这些命令**不是**引擎内建，而是 .NET 运行期能力的封装
//   （Dictionary / XmlDocument+XPath / DataTable / 反射）。本移植不引入数据库、
//   不引入第三方 XML 库：按文档语义**自己实现等价物**，只用已链接的 Qt6::Core。
// ---------------------------------------------------------------------------

#include "print_template.h"
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QStringList>
#include <stdexcept>

#include "fork_extension.h"
#include "ExtensionApi/extension_api.h"
#include "fork_support.h"
#include "extension_api_adapter.h"
#include "expression_ast.h"
#include "variable_storage.h"
#include "GameData/era_binary_data.h"
#include "../GameData/file_system_io.h"

namespace forkxml { void registerXmlExtensions(ExtensionRegistry& ext, ExtensionContext& context); }
namespace forkdt { void registerDataTableExtensions(ExtensionRegistry& ext, ExtensionContext& context); }
namespace forkem  { void registerEmExtensions(ExtensionRegistry& ext, ExtensionContext& context); }

// ===========================================================================
// 共享工具（fork_support.h 的实现）
// ===========================================================================
namespace forksupport {
// 扩展层**没有段身份**：它拿到的是脚本传进来的变量名，而调用点永远是「求值器/
// 执行引擎当前正在跑的那一帧」。所以这里唯一正确的作用域就是存储此刻的当前帧
// —— 但这是**扩展层自己声明**的（显式读 + 显式传参），不是存储层替它猜。
// 若将来把扩展改成异步/延迟执行，这一行就是必须重新设计的唯一位置。
eravar::ScopeId currentFrameScope(VariableStorage* storage) {
    return storage ? storage->privateScopeId() : eravar::kGlobalScope;
}

QString refTargetName(const ExpressionNode* node) {
    if (node == nullptr || node->kind() != NodeKind::Variable) return QString();
    return static_cast<const VariableNode*>(node)->name();
}

int arrayCapacity(VariableStorage* storage, const QString& name) {
    if (storage == nullptr || name.isEmpty()) return 0;
    const int cfg = storage->variableConfig().getSize1D(name);
    if (cfg > 0) return cfg;
    const int live = storage->arraySize(name, currentFrameScope(storage));
    return live > 0 ? live : 0;
}

double readFloat(VariableStorage* storage, const QString& name, int index) {
    if (storage == nullptr || name.isEmpty() || index < 0) return 0.0;
    return storage->readFloatByName(name, {index}, currentFrameScope(storage));
}

void writeFloat(VariableStorage* storage, const QString& name, int index, double value) {
    if (storage == nullptr || name.isEmpty() || index < 0) return;
    storage->writeFloatByName(name, {index}, value, currentFrameScope(storage));
}

void writeInt(VariableStorage* storage, const QString& name, int index, qint64 value) {
    if (storage == nullptr || name.isEmpty() || index < 0) return;
    // 走「名字 + 下标 -> 整数存储」的**唯一原语**（resolveIntLocus 的判定只在
    // 那里定义一次）：LOCAL/ARG 这类**系统数组**不是 setSystemVariable 的
    // 一维系统变量（那张表里没有 LOCAL/ARG），旧写法会静默丢掉写入 ——
    // `DT_SELECT "t", 过滤, , LOCAL` 的 LOCAL:0 永远是 0。
    storage->writeIntByName(name, {index}, value, currentFrameScope(storage));
}

void writeStr(VariableStorage* storage, const QString& name, int index, const QString& value) {
    if (storage == nullptr || name.isEmpty() || index < 0) return;
    // 同上：字符串侧的唯一施加点是 setStringSlot（LOCALS/ARGS/RESULTS/角色串
    // 全在这条链上），不再按 hasSystemVariable 二分。
    storage->setStringSlot(name, {index}, FlatStringValue(value), currentFrameScope(storage));
}

bool matchesPrefix(const QString& name, const QString& pattern) {
    return name.size() >= pattern.size()
        && name.left(pattern.size()).compare(pattern, Qt::CaseInsensitive) == 0;
}

bool matchesSuffix(const QString& name, const QString& pattern) {
    return name.size() >= pattern.size()
        && name.right(pattern.size()).compare(pattern, Qt::CaseInsensitive) == 0;
}

bool matchesContains(const QString& name, const QString& pattern) {
    return name.contains(pattern, Qt::CaseInsensitive);
}

} // namespace forksupport

namespace forkmap {
struct OrderedMap {
    // C# Creator.Method.cs:1839-1842 uses Dictionary.Remove/indexer.
    // Target runtime v10.0.0 Dictionary.cs:600-605,1344-1346 reuses removed
    // slots in LIFO order; :1795-1803/:2035-2043 enumerate live slots by index.
    QStringList entryKeys;
    QList<qsizetype> freeSlots;
    QHash<QString, qsizetype> indices;
    QHash<QString, QString> values;

    void set(const QString& k, const QString& v) {
        if (!values.contains(k)) {
            const qsizetype index = freeSlots.isEmpty() ? entryKeys.size() : freeSlots.takeLast();
            if (index == entryKeys.size()) entryKeys.append(k);
            else entryKeys[index] = k;
            indices.insert(k, index);
        }
        values.insert(k, v);
    }
    [[nodiscard]] QStringList keys() const {
        QStringList result;
        result.reserve(values.size());
        for (qsizetype i = 0; i < entryKeys.size(); ++i) {
            const auto it = indices.constFind(entryKeys[i]);
            if (it != indices.cend() && it.value() == i) result.append(entryKeys[i]);
        }
        return result;
    }
    [[nodiscard]] bool has(const QString& k) const { return values.contains(k); }
    [[nodiscard]] QString get(const QString& k) const { return values.value(k); }
    void remove(const QString& k) {
        const auto it = indices.find(k);
        if (it == indices.end()) return;
        freeSlots.append(it.value());
        entryKeys[it.value()].clear();
        indices.erase(it);
        values.remove(k);
    }
    void clear() { entryKeys.clear(); freeSlots.clear(); indices.clear(); values.clear(); }
    [[nodiscard]] int size() const { return values.size(); }
};

struct Store { QHash<QString, OrderedMap> objects; };
}

namespace {

using namespace forksupport;
using forkmap::OrderedMap;

// ===========================================================================
// MAP_* —— 字符串关联数组（C# VariableData.DataStringMaps: Dictionary<string,string>）
//
// Creator.cs:265-278；实现 Creator.Method.cs:1780-1960。
//
// 顺序：匹配目标 .NET 10 Dictionary 的 entry 索引枚举和删除槽 LIFO 复用。
// MAP_GETKEYS / MAP_TOXML / 二进制采集共用 keys()；不另行排序。
// ===========================================================================
// MAP_TOXML 的确切格式（无换行、无缩进、**不做 XML 转义** —— 对齐 C# 源码）
QString mapToXml(const OrderedMap& m) {
    QString out = QStringLiteral("<map>");
    for (const QString& k : m.keys()) {
        out += QStringLiteral("<p><k>") + k + QStringLiteral("</k><v>")
             + m.values.value(k) + QStringLiteral("</v></p>");
    }
    out += QStringLiteral("</map>");
    return out;
}

// MAP_FROMXML：从 "<map><p><k>k</k><v>v</v></p>…</map>" 读入。
// 对齐 C#：以 XPath "/map/p" 选节点，每个 <p> 下 <k>/<v> **各恰好一个**才处理；
// 键取 InnerText、值取 InnerXml。这里用最小手写扫描（不引入 XML 库）。
bool mapFromXml(const QString& xml, OrderedMap& out) {
    const QString trimmed = xml.trimmed();
    if (!trimmed.startsWith(QLatin1String("<map"))) return false;
    int pos = 0;
    while (true) {
        const int pBegin = trimmed.indexOf(QLatin1String("<p>"), pos);
        if (pBegin < 0) break;
        const int pEnd = trimmed.indexOf(QLatin1String("</p>"), pBegin);
        if (pEnd < 0) break;
        const QString body = trimmed.mid(pBegin + 3, pEnd - pBegin - 3);
        pos = pEnd + 4;

        const int kBegin = body.indexOf(QLatin1String("<k>"));
        const int kEnd = body.indexOf(QLatin1String("</k>"));
        const int vBegin = body.indexOf(QLatin1String("<v>"));
        const int vEnd = body.indexOf(QLatin1String("</v>"));
        if (kBegin < 0 || kEnd < 0 || vBegin < 0 || vEnd < 0) continue;
        if (body.indexOf(QLatin1String("<k>"), kBegin + 3) >= 0) continue;   // 必须恰好 1 个
        if (body.indexOf(QLatin1String("<v>"), vBegin + 3) >= 0) continue;
        out.set(body.mid(kBegin + 3, kEnd - kBegin - 3),
                body.mid(vBegin + 3, vEnd - vBegin - 3));
    }
    return true;
}

// ===========================================================================
// ENUM* —— 名字枚举（Creator.cs:226-235；实现 Creator.Method.cs:151-260）
//
// 匹配一律 ToUpper() 后比较（不区分大小写），输出保持原样、**不排序**；
// 空前缀不匹配任何名字 -> 0；返回值是**写入个数**（受目标数组容量限制）。
// 目标：第 2 参给定 = 该字符串数组，省略 = 系统数组 RESULTS。
// ===========================================================================
enum class EnumAction { BeginsWith, EndsWith, With };

void registerEnumExtensionsImpl(emuera::extension::Registrar& registrar)
{
    struct Entry { const char* base; int kind; };
    const Entry groups[] = {{"ENUMFUNC", 0}, {"ENUMVAR", 1}, {"ENUMMACRO", 2}};
    const struct Suffix { const char* text; int action; } suffixes[] = {
        {"BEGINSWITH", 0}, {"ENDSWITH", 1}, {"WITH", 2},
    };
    for (const Entry& group : groups) {
        for (const auto& suffix : suffixes) {
            const QString name = QString::fromLatin1(group.base) + QLatin1String(suffix.text);
            const int action = suffix.action;
            registrar.registerExpression(name, emuera::extension::ValueType::Int, 1, 2,
                [kind = group.kind, action](const emuera::extension::Call& call,
                                             emuera::extension::Runtime& runtime, QVariant& out) {
                    const QString pattern = call.arguments.at(0).value.toString();
                    const QStringList names = kind == 0 && runtime.functionNames ? runtime.functionNames()
                        : kind == 1 && runtime.variableNames ? runtime.variableNames()
                        : kind == 2 && runtime.macroNames ? runtime.macroNames() : QStringList();
                    QStringList hits;
                    for (const QString& value : names) {
                        const bool match = action == 0
                            ? matchesPrefix(value, pattern)
                            : action == 1 ? matchesSuffix(value, pattern) : matchesContains(value, pattern);
                        if (match) hits.append(value);
                    }
                    const QString target = call.arguments.size() >= 2
                        ? call.arguments.at(1).referenceName : QString();
                    const QString output = target.isEmpty() ? QStringLiteral("RESULTS") : target;
                    const int capacity = runtime.variables.arrayCapacity
                        ? runtime.variables.arrayCapacity(output) : 0;
                    const int count = capacity > 0 ? qMin(capacity, hits.size()) : hits.size();
                    for (int i = 0; i < count; ++i)
                        if (runtime.variables.writeString) runtime.variables.writeString(output, i, hits.at(i));
                    out = QVariant::fromValue<qint64>(count);
                    return true;
                });
        }
    }
    registrar.registerExpression(QStringLiteral("ENUMFILES"), emuera::extension::ValueType::Int, 1, 4,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const QString dir = call.arguments.at(0).value.toString();
            if (dir.isEmpty() || QDir::isAbsolutePath(dir) || dir.contains(QLatin1String(".."))) {
                out = QVariant::fromValue<qint64>(-1); return true;
            }
            const QString pattern = call.arguments.size() > 1
                ? call.arguments.at(1).value.toString() : QStringLiteral("*");
            const bool recursive = call.arguments.size() > 2
                && call.arguments.at(2).value.toLongLong() != 0;
            std::optional<QStringList> files = runtime.enumerateFiles
                ? runtime.enumerateFiles(dir, pattern, recursive) : std::nullopt;
            if (!files) { out = QVariant::fromValue<qint64>(-1); return true; }
            const QString output = call.arguments.size() >= 4
                ? call.arguments.at(3).referenceName : QStringLiteral("RESULTS");
            const int capacity = runtime.variables.arrayCapacity
                ? runtime.variables.arrayCapacity(output) : 0;
            const int count = capacity > 0 ? qMin(capacity, files->size()) : files->size();
            for (int i = 0; i < count; ++i)
                if (runtime.variables.writeString) runtime.variables.writeString(output, i, files->at(i));
            out = QVariant::fromValue<qint64>(count);
            return true;
        });
}

} // namespace

void registerEnumExtensions(emuera::extension::Registrar& registrar)
{
    registerEnumExtensionsImpl(registrar);
}

bool registerCallSharpMethod(ExtensionContext& context, const QString& name,
                             ExtensionContext::CallSharpMethod method)
{
    const QString key = name.trimmed().toUpper();
    if (key.isEmpty() || !method || context.callSharpMethods.contains(key)) return false;
    context.callSharpMethods.insert(key, std::move(method));
    return true;
}

void registerCallSharpExtension(ExtensionRegistry& registry, ExtensionContext& context)
{
    registry.reg(QStringLiteral("CALLSHARP"), [&context](const LogicalLine& line, const QList<Operand>& args) {
        if (line.isError || !line.argument.typeOk)
            throw std::runtime_error((line.errMes().isEmpty() ? line.argument.typeError : line.errMes()).toStdString());
        if (args.isEmpty() || !args.first().isString || args.first().raw.isEmpty())
            throw std::runtime_error("CALLSHARP requires a method name");

        // Check the host registry before evaluating argument expressions. The
        // emuera.sk script runner rejects a missing method before DoInstruction.
        const QString& name = args.first().raw;
        const auto method = context.callSharpMethods.constFind(name.toUpper());
        if (method == context.callSharpMethods.constEnd()) {
            throw std::runtime_error(QStringLiteral("No native method %1 found (CALLSHARP at %2)")
                .arg(name, line.position.toString()).toStdString());
        }
        for (qsizetype i = 1; i < args.size(); ++i) {
            const auto& arg = args.at(i);
            if (!arg.omitted && (!arg.ast || (!arg.isString && !context.evaluateNode)))
                throw std::runtime_error(QStringLiteral("CALLSHARP argument %1 has no evaluable AST").arg(i).toStdString());
        }
        auto call = makeExtensionCall(line, context);
        call.name = name;
        call.arguments.removeFirst();
        for (qsizetype i = 0; i < call.arguments.size(); ++i) {
            const auto& arg = call.arguments.at(i);
            if (!arg.omitted && !arg.value.isValid())
                throw std::runtime_error(QStringLiteral("CALLSHARP failed to evaluate argument %1 for %2")
                    .arg(i + 1).arg(name).toStdString());
        }
        auto runtime = makeExtensionRuntime(context);
        if (!method.value()(call, runtime))
            throw std::runtime_error(QStringLiteral("CALLSHARP host method %1 rejected the call").arg(name).toStdString());
        return true;
    });
}

// ---------------------------------------------------------------------------
// Legacy 注册入口。XML/DT 与需要 AST/VariableStorage 细节的 EM 函数暂时由内部适配器导入公共注册表。
// ---------------------------------------------------------------------------
// EM 存档按名单顺序采集；Map 内部键值保持目标 Dictionary 的枚举顺序。
namespace forkmap {
void clear(VariableStorage& owner, const QStringList& keys)
{
    auto& objects = owner.forkMaps().objects;
    for (const QString& key : keys) {
        const auto it = objects.find(key);
        if (it != objects.end()) it->clear();
    }
}

QList<EraBinaryData::Extension> capture(const VariableStorage& owner, const QStringList& keys)
{
    QList<EraBinaryData::Extension> out;
    for (const QString& key : keys) {
        const auto it = owner.forkMaps().objects.constFind(key);
        if (it == owner.forkMaps().objects.cend()) continue;
        EraBinaryData::Extension e; e.tag = quint8(EraSave1808::EmTag::Map); e.key = key;
        for (const QString& k : it->keys()) e.pairs.append({k, it->get(k)});
        out.append(std::move(e));
    }
    return out;
}
// 读档：把一项 MAP 段按键写回 store（顺序即存档顺序，C# Dictionary 的实际表现）。
// XML / DT 的恢复入口在各自模块；统一入口见 ExtensionSaveAdapter::restore。
void restoreMap(VariableStorage& owner, const QString& key, const QList<QPair<QString, QString>>& pairs)
{
    OrderedMap m;
    for (const auto& kv : pairs) m.set(kv.first, kv.second);
    owner.forkMaps().objects.insert(key, m);
}
bool create(VariableStorage& owner, const QString& key)
{
    auto& objects = owner.forkMaps().objects;
    if (objects.contains(key)) return false;
    objects.insert(key, OrderedMap{});
    return true;
}

bool exists(const VariableStorage& owner, const QString& key)
{
    return owner.forkMaps().objects.contains(key);
}

void release(VariableStorage& owner, const QString& key)
{
    owner.forkMaps().objects.remove(key);
}

bool set(VariableStorage& owner, const QString& key, const QString& name, const QString& value)
{
    auto& objects = owner.forkMaps().objects;
    if (!objects.contains(key)) return false;
    objects[key].set(name, value);
    return true;
}

int has(const VariableStorage& owner, const QString& key, const QString& name)
{
    const auto& objects = owner.forkMaps().objects;
    if (!objects.contains(key)) return -1;
    return objects[key].has(name) ? 1 : 0;
}

int remove(VariableStorage& owner, const QString& key, const QString& name)
{
    auto& objects = owner.forkMaps().objects;
    if (!objects.contains(key)) return -1;
    objects[key].remove(name);
    return 1;
}

int clear(VariableStorage& owner, const QString& key)
{
    auto& objects = owner.forkMaps().objects;
    if (!objects.contains(key)) return -1;
    objects[key].clear();
    return 1;
}

int size(const VariableStorage& owner, const QString& key)
{
    const auto& objects = owner.forkMaps().objects;
    return objects.contains(key) ? objects[key].size() : -1;
}

QString get(const VariableStorage& owner, const QString& key, const QString& name)
{
    const auto& objects = owner.forkMaps().objects;
    return objects.contains(key) ? objects[key].get(name) : QString();
}

QString toXml(const VariableStorage& owner, const QString& key)
{
    const auto& objects = owner.forkMaps().objects;
    return objects.contains(key) ? mapToXml(objects[key]) : QString();
}

bool fromXml(VariableStorage& owner, const QString& key, const QString& xml)
{
    auto& objects = owner.forkMaps().objects;
    if (!objects.contains(key)) return false;
    return mapFromXml(xml, objects[key]);
}

QStringList keys(const VariableStorage& owner, const QString& key)
{
    const auto& objects = owner.forkMaps().objects;
    return objects.contains(key) ? objects[key].keys() : QStringList();
}
} // namespace forkmap

void registerMapExtensions(emuera::extension::Registrar& registrar)
{
    using emuera::extension::ValueType;
    const auto integer = [](qint64 value) { return QVariant::fromValue<qint64>(value); };
    registrar.registerExpression(QStringLiteral("MAP_CREATE"), ValueType::Int, 1, 1,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const QString key = call.arguments.at(0).value.toString();
            out = QVariant::fromValue<qint64>(runtime.map.create && runtime.map.create(key) ? 1 : 0);
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_EXIST"), ValueType::Int, 1, 1,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const QString key = call.arguments.at(0).value.toString();
            out = QVariant::fromValue<qint64>(runtime.map.exists && runtime.map.exists(key) ? 1 : 0);
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_RELEASE"), ValueType::Int, 1, 1,
        [integer](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            if (runtime.map.release) runtime.map.release(call.arguments.at(0).value.toString());
            out = integer(1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_SET"), ValueType::Int, 3, 3,
        [integer](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const auto& a = call.arguments;
            out = integer(runtime.map.set && runtime.map.set(a.at(0).value.toString(), a.at(1).value.toString(), a.at(2).value.toString()) ? 1 : -1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_HAS"), ValueType::Int, 2, 2,
        [integer](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const auto& a = call.arguments;
            out = integer(runtime.map.has ? runtime.map.has(a.at(0).value.toString(), a.at(1).value.toString()) : -1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_REMOVE"), ValueType::Int, 2, 2,
        [integer](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const auto& a = call.arguments;
            out = integer(runtime.map.remove ? runtime.map.remove(a.at(0).value.toString(), a.at(1).value.toString()) : -1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_CLEAR"), ValueType::Int, 1, 1,
        [integer](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            out = integer(runtime.map.clear ? runtime.map.clear(call.arguments.at(0).value.toString()) : -1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_SIZE"), ValueType::Int, 1, 1,
        [integer](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            out = integer(runtime.map.size ? runtime.map.size(call.arguments.at(0).value.toString()) : -1);
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_GET"), ValueType::Str, 2, 2,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const auto& a = call.arguments;
            out = runtime.map.get ? runtime.map.get(a.at(0).value.toString(), a.at(1).value.toString()) : QString();
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_TOXML"), ValueType::Str, 1, 1,
        [](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            out = runtime.map.toXml ? runtime.map.toXml(call.arguments.at(0).value.toString()) : QString();
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_FROMXML"), ValueType::Int, 2, 2,
        [integer](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            const auto& a = call.arguments;
            out = integer(runtime.map.fromXml && runtime.map.fromXml(a.at(0).value.toString(), a.at(1).value.toString()) ? 1 : 0);
            return true;
        });
    registrar.registerExpression(QStringLiteral("MAP_GETKEYS"), ValueType::Str, 1, 3,
        [integer](const emuera::extension::Call& call, emuera::extension::Runtime& runtime, QVariant& out) {
            if (!runtime.map.keys) { out = QString(); return true; }
            const QStringList names = runtime.map.keys(call.arguments.at(0).value.toString());
            if (call.arguments.size() == 1) { out = names.join(QLatin1Char(',')); return true; }
            const int flagIndex = call.arguments.size() == 2 ? 1 : 2;
            if (call.arguments.at(flagIndex).value.toLongLong() == 0) { out = QString(); return true; }
            const QString target = call.arguments.size() == 2 ? QStringLiteral("RESULTS") : call.arguments.at(1).referenceName;
            const int capacity = runtime.variables.arrayCapacity ? runtime.variables.arrayCapacity(target) : 0;
            const int count = capacity > 0 ? qMin(capacity, names.size()) : names.size();
            for (int i = 0; i < count; ++i)
                if (runtime.variables.writeString) runtime.variables.writeString(target, i, names.at(i));
            if (runtime.setResult) runtime.setResult(integer(names.size()), false);
            out = call.arguments.size() == 2 && count > 0 ? QVariant(names.first()) : QVariant(QString());
            return true;
        });
}

void registerForkExtensions(ExtensionRegistry& ext, ExtensionContext& context)
{

    // ---------------- EM 私family「追加関数」：EXISTFILE / ISDEFINED /
    //                REGEXPMATCH / HTML_STRINGLEN / HTML_SUBSTRING / HTML_STRINGLINES
    forkem::registerEmExtensions(ext, context);

    // ---------------- 转交：XML_* / DT_* ----------------
    forkxml::registerXmlExtensions(ext, context);
    forkdt::registerDataTableExtensions(ext, context);
}

const forkmap::Store& VariableStorage::forkMaps() const
{
    if (!m_forkMaps) m_forkMaps = std::make_shared<forkmap::Store>();
    return *m_forkMaps;
}

forkmap::Store& VariableStorage::forkMaps()
{
    return const_cast<forkmap::Store&>(std::as_const(*this).forkMaps());
}
