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
#include "variable_table.h"
#include "ast_builder.h"
#include "save_variable_map.h"
#include "variable_storage.h"
#include <limits>
#include <atomic>
#include "system_variables.h"
#include "sk_audio_constants.h"
#include "csharp_identifier_names.h"
#include <QDebug>
#include <QStringList>
#include <QCoreApplication>

namespace {

// Emuera 的 `大文字小文字の違いを無視する:YES`（ICVariable）语义：
// 标识符（变量名 / 函数名）大小写不敏感，内部统一用大写做键。
// perf：find/localsOf/typeOf 每次查表都经过这里 —— 只有**确实含小写字母**时
// 才真正 toUpper()（纯 CJK 名字 toUpper() 恒等，此前每次都要分配 + 逐字符转换；
// 判定口径与 eraUpperKey 一致：ASCII 小写直判，非 ASCII 走 QChar::isLower）。
QString nk(const QString& name) {
    for (const QChar c : name) {
        const ushort u = c.unicode();
        if ((u >= 'a' && u <= 'z') || (u >= 0x80 && c.isLower())) return name.toUpper();
    }
    return name;
}

// ---- 调试统计（默认关闭）----
// EMUERA_KIND_STATS=1 时按 kind 数「变量分词」的判定结果；dump_warnings
// --kind-stats 打印后清零。只用于核对 Dynamic 占比，不在默认路径上。
namespace {
std::atomic<qint64> g_accessKindCount[16];
bool kindStatsEnabled() {
    static const bool on = qEnvironmentVariableIsSet("EMUERA_KIND_STATS");
    return on;
}
const char* accessKindName(VariableNode::AccessKind k) {
    switch (k) {
    case VariableNode::AccessKind::Dynamic:    return "Dynamic";
    case VariableNode::AccessKind::GlobalInt1: return "GlobalInt1";
    case VariableNode::AccessKind::GlobalInt2: return "GlobalInt2";
    case VariableNode::AccessKind::GlobalInt3: return "GlobalInt3";
    case VariableNode::AccessKind::GlobalStr1: return "GlobalStr1";
    case VariableNode::AccessKind::GlobalStr2: return "GlobalStr2";
    case VariableNode::AccessKind::GlobalStr3: return "GlobalStr3";
    case VariableNode::AccessKind::LocalSlot:  return "LocalSlot";
    case VariableNode::AccessKind::ArgSlot:    return "ArgSlot";
    case VariableNode::AccessKind::LocalStr:   return "LocalStr";
    case VariableNode::AccessKind::ArgStr:     return "ArgStr";
    case VariableNode::AccessKind::Param:      return "Param";
    case VariableNode::AccessKind::Pseudo:     return "Pseudo";
    case VariableNode::AccessKind::System:     return "System";
    case VariableNode::AccessKind::Chara:      return "Chara";
    case VariableNode::AccessKind::Const:      return "Const";
    }
    return "?";
}
// 析构即计数：computeVariableAccess 有多处提前 return，用作用域守卫统一收口。
struct KindCounter {
    const VariableNode& var;
    ~KindCounter() {
        if (kindStatsEnabled())
            g_accessKindCount[int(var.accessKind)].fetch_add(1, std::memory_order_relaxed);
    }
};
} // namespace

// Classification belongs to VariableStorage; this pass only records its result.
void computeVariableAccess(VariableNode& var, const VariableTable& table,
                           const QString& function, const QSet<QString>* paramNames) {
    const KindCounter counter{var};
    const auto access = VariableStorage::resolveVariableAccess(
        var.name(), table.find(var.name(), function),
        paramNames && paramNames->contains(nk(var.name())), var.characterData, var.readOnly);
    var.accessKind = access.kind;
    var.accessKey = access.key;
}

// 下标节点的装载期常量值（唯一写入点）。
// 前置条件：*idx 已在本趟定型完毕（accessKind 等就绪）—— 因此只在
// VariableNode 的子下标递归**之后**调用。形态判定走 index_bounds 的唯一一份
// isConstantIndexExpression；求值走装载层注入的 evalConst（与运行期同一
// ExpressionEvaluator），保证算出来的值与运行期逐位一致。
void fillConstantIndex(ExpressionNode& idx,
                       const indexbounds::ConstNameResolver& resolveConst,
                       const VariableTable::ConstantIndexEvaluator& evalConst) {
    // 快速路径 1：字面量直接就是值（语料里绝大多数下标）。这一步**不需要**
    // 装载期求值器 —— 直接用测试/局部路径（只 applyTypes、不注入求值器）也得
    // 到同一个字段，两趟判定因此永远只读字段，不再看 AST 形态。
    if (idx.kind() == NodeKind::Literal) {
        const auto& lit = static_cast<const LiteralNode&>(idx);
        if (!lit.isInteger()) {
            idx.constantIndex = {};
            return;
        }
        idx.constantIndex.value = lit.intValue();
        idx.constantIndex.state = indexbounds::ConstantIndexState::Value;
        return;
    }
    // 快速路径 2：`-字面量`（旧路第二处模式匹配的形态）直接取负，同样不求值。
    if (idx.kind() == NodeKind::UnaryOp) {
        const auto& un = static_cast<const UnaryOpNode&>(idx);
        if (!un.isPostfix() && un.op().type() == TokenType::MINUS && un.operand()
            && un.operand()->kind() == NodeKind::Literal) {
            const auto& lit = static_cast<const LiteralNode&>(*un.operand());
            if (!lit.isInteger()) {
                idx.constantIndex = {};
                return;
            }
            const qint64 v = lit.intValue();
            if (v != std::numeric_limits<qint64>::min()) {
                idx.constantIndex.value = -v;
                idx.constantIndex.state = indexbounds::ConstantIndexState::Value;
                return;
            }
        }
    }
    // 其余形态（常量名 / 算术组合）需要装载期求值：没有求值器时保持 Unknown
    // （清空是必要的：同一节点可能先按一个作用域定型、再按另一个作用域定型）。
    if (!evalConst) {
        idx.constantIndex = {};
        return;
    }
    if (!indexbounds::isConstantIndexExpression(idx, resolveConst)) {
        idx.constantIndex = {};
        return;
    }
    // 求值前先清空本字段：evalConst 是装载期常量求值的**唯一**入口，它把
    // 「已有 Value」当作构建期算过的缓存直接返回（见 load_passes::constantValueAt）。
    // 不清空的话，同一节点被按另一个作用域重新定型时会读到上一次的值。
    idx.constantIndex = {};
    const std::optional<qint64> v = evalConst(idx);
    idx.constantIndex.value = v.value_or(0);
    idx.constantIndex.state = v.has_value() ? indexbounds::ConstantIndexState::Value
                                            : indexbounds::ConstantIndexState::Invalid;
}

// 递归把类型回填到 AST 的变量节点（其余节点仅递归）
void walkApply(ExpressionNode& node, const VariableTable& table, const QString& function,
               const QSet<QString>* paramNames,
               const VariableTable::ConstantIndexEvaluator& evalConst,
               const indexbounds::ConstNameResolver& resolveConst,
               bool* needsScope) {
    switch (node.kind()) {
    case NodeKind::Variable: {
        auto& var = static_cast<VariableNode&>(node);
        const OperandType t = table.typeOf(var.name(), function);
        if (isKnown(t)) var.setValueType(t);
        if (const auto* d = table.find(var.name(), function)) {
            var.dimension = d->dimension; var.characterData = d->isCharaData;
            var.readOnly = d->isConst; var.lengths = d->isReference ? QList<int>() : d->lengths;
        } else {
            const auto meta = sysvar::systemVariableMetadataDyn(var.name().toStdString());
            if (meta.type != OperandType::Unknown) {
                var.dimension = meta.dimension;
                var.characterData = meta.characterData;
                var.readOnly = meta.readOnly;
                var.lengths.clear();
            }
        }
        computeVariableAccess(var, table, function, paramNames);
        // 条件求值的装载期判据（与 accessKind 同一趟、同一写入点）：
        // 任一引用需要执行位置 -> 整棵树 needsScope。下标里的引用同样递归计入。
        if (needsScope && VariableNode::needsExecutionScope(var.accessKind))
            *needsScope = true;
        // 先递归（子下标定型）再回填常量值：isConstantIndexExpression 读的是
        // 子节点**定型后**的 accessKind，值是求值器按同一棵（已定型）树算的。
        for (auto& idx : var.indices()) {
            if (idx) walkApply(*idx, table, function, paramNames, evalConst, resolveConst, needsScope);
        }
        for (auto& idx : var.indices()) {
            if (idx) fillConstantIndex(*idx, resolveConst, evalConst);
        }
        break;
    }
    case NodeKind::BinaryOp: {
        auto& op = static_cast<BinaryOpNode&>(node);
        if (op.left())  walkApply(*op.left(), table, function, paramNames, evalConst, resolveConst, needsScope);
        if (op.right()) walkApply(*op.right(), table, function, paramNames, evalConst, resolveConst, needsScope);
        break;
    }
    case NodeKind::UnaryOp: {
        auto& op = static_cast<UnaryOpNode&>(node);
        if (op.operand()) walkApply(*op.operand(), table, function, paramNames, evalConst, resolveConst, needsScope);
        break;
    }
    case NodeKind::Function: {
        auto& fn = static_cast<FunctionNode&>(node);
        // 变量身份实参的内建函数按名字解析数组，而不是读取 VariableNode 的
        // accessKey；即使节点的标量读取不需要 scope，数组查询仍需要当前私有域。
        // 从参数声明统一识别，覆盖 FINDELEMENT/MATCH/SUMARRAY/STRJOIN 等。
        // VARSIZE 也可用字符串给出数组名，参数树里不一定有 VariableNode。
        const auto* spec = fn.builtinSpec();
        if (needsScope && spec
            && (spec->op == BuiltinOp::VarSize
                || spec->argPattern.find_first_of("vntA1c") != std::string_view::npos))
            *needsScope = true;
        for (auto& a : fn.arguments()) {
            if (a) walkApply(*a, table, function, paramNames, evalConst, resolveConst, needsScope);
        }
        break;
    }
    case NodeKind::If: {
        auto& n = static_cast<IfNode&>(node);
        if (n.condition()) walkApply(*n.condition(), table, function, paramNames, evalConst, resolveConst, needsScope);
        if (n.thenExpr())  walkApply(*n.thenExpr(), table, function, paramNames, evalConst, resolveConst, needsScope);
        if (n.elseExpr())  walkApply(*n.elseExpr(), table, function, paramNames, evalConst, resolveConst, needsScope);
        break;
    }
    case NodeKind::StrForm: {
        auto& n = static_cast<StrFormNode&>(node);
        for (auto& p : n.parts()) {
            if (p.type == StrFormPartType::Expression && p.expression) {
                walkApply(*p.expression, table, function, paramNames, evalConst, resolveConst, needsScope);
                if (p.width) walkApply(*p.width, table, function, paramNames, evalConst, resolveConst, needsScope);
            }
        }
        break;
    }
    case NodeKind::Literal:
        break;
    }
}

} // namespace

// ---- 调试：访问描述符判定分布（默认关闭，见上方 KindCounter）----
QMap<QString, qint64> VariableTable::accessKindHistogram() {
    QMap<QString, qint64> out;
    for (int i = 0; i < 16; ++i) {
        const qint64 n = g_accessKindCount[i].load(std::memory_order_relaxed);
        if (n > 0) out.insert(QString::fromLatin1(accessKindName(VariableNode::AccessKind(i))), n);
    }
    return out;
}

void VariableTable::resetAccessKindHistogram() {
    for (int i = 0; i < 16; ++i) g_accessKindCount[i].store(0, std::memory_order_relaxed);
}

namespace {

// 两份声明是否等价（同名重复声明是否无害）
bool sameDeclaration(const VariableDecl& a, const VariableDecl& b) {
    return a.type == b.type && a.scope == b.scope && a.dimension == b.dimension
           && a.lengths == b.lengths && a.isConst == b.isConst
           && a.isReference == b.isReference && a.isReferenceByName == b.isReferenceByName
           && a.isCharaData == b.isCharaData
           && a.isSavedata == b.isSavedata && a.isGlobal == b.isGlobal;
}

} // namespace

// C# IdentifierDictionary.cs:134-184 注册优先级；:295-323/:393-420 均 level 2。
VariableTable::NameConflict VariableTable::userNameConflict(const QString& name, bool includeExtensions) const {
    const QString key = name.toUpper();
    static const QSet<QString> reserved = {"IS", "TO", "INT", "STR", "REFFUNC", "STATIC",
        "DYNAMIC", "GLOBAL", "PRIVATE", "SAVEDATA", "CHARADATA", "REF", "__DEBUG__", "__SKIP__", "_"};
    if (reserved.contains(key) || SkAudio::constant(key)) return NameConflict::Reserved;
    const auto spelling = key.toStdString();
    if (isBuiltinFunction(spelling)) return NameConflict::SystemMethod;
    // 私家 VariableData.cs:149-351 实际 token 注册，而非 VariableCode 枚举。
    static const QSet<QString> privateBuiltins = {"DAYNAME", "TIMENAME", "MONEYNAME",
        "GAMEBASE_URL", "GAMEBASE_VERSIONNAME"};
    if (privateBuiltins.contains(key)
        || (key != QLatin1String("NOTUSE_38") && isKnown(sysvar::systemVariableType(key.toStdString()))))
        return NameConflict::SystemVariable;
    const auto statement = AstBuilder::extensionStatementGroup(key);
    // The C# mirror includes fork names. Actual registrations take precedence
    // for those names. Core expression functions still win above.
    if (!statement || *statement == ExtensionGroup::Unspecified) {
        if (csharpnames::contains(csharpnames::methods, spelling)) return NameConflict::SystemMethod;
        if (csharpnames::contains(csharpnames::instructions, spelling)) return NameConflict::SystemInstrument;
    }
    // SET has an internal argument spec, but C# permits it as a variable name.
    if (key != QLatin1String("SET") && AstBuilder::isCoreInstructionName(key))
        return NameConflict::SystemInstrument;
    if (includeExtensions && ((statement && m_extensions.enabled(*statement))
                              || findExtensionFunction(spelling, m_extensions)))
        return NameConflict::SystemInstrument;
    if (m_macroNames.contains(key)) return NameConflict::UserMacro;
    if (m_globals.contains(key)) return NameConflict::UserGlobalVariable;
    if (m_refMethodNames.contains(key)) return NameConflict::UserRefMethod;
    return NameConflict::None;
}

VariableTable::DeclStatus VariableTable::addChecked(const VariableDecl& decl) {
    if (decl.name.isEmpty()) return DeclStatus::Conflict;
    // 插入即失效缓存（缓存是整表/每函数快照，add 在装载期/单测里都可能发生在
    // 缓存建立之后）：declarationsRef / localsOfRef / localNamesOfRef 一并清。
    // 装载期没有运行期调用方，缓存为空，清空是零成本的。
    const struct CacheInvalidator {
        VariableTable& t;
        ~CacheInvalidator() {
            t.m_declarationsCache.clear();
            t.m_localsRefCache.clear();
            t.m_localNamesRefCache.clear();
        }
    } invalidator{*this};
    const QString nameKey = nk(decl.name);
    if (decl.scope == VarScope::Local && !decl.scopeKey.isEmpty()) {
        // 段身份文本**大小写敏感**（含脚本名）：绝不 toUpper。
        auto& fmap = m_locals[decl.scopeKey];
        const auto existing = fmap.constFind(nameKey);
        if (existing != fmap.constEnd()) {
            // first-wins：保留首次声明（含其维数/初值），后续重复声明不再覆盖，
            // 否则 `#DIM A, 3` 之后再出现一个 `#DIM A` 会把数组尺寸抹掉。
            return sameDeclaration(existing.value(), decl) ? DeclStatus::DuplicateSame
                                                           : DeclStatus::Conflict;
        }
        fmap.insert(nameKey, decl);
        if (decl.isConst && decl.type == OperandType::Float) m_hasFloatConst = true;
        if (decl.isCharaData && !m_charaData.contains(nameKey))
            m_charaData.insert(nameKey, decl);
        // 段身份键的大写索引（first-wins：同一段的多条声明共用同一个原文键）
        m_localScopeByUpper.insert(decl.scopeKey.toUpper(), decl.scopeKey);
        // 维护反向索引（唯一性用于无函数上下文时的类型解析）
        const int c = m_localNameCount.value(nameKey, 0) + 1;
        m_localNameCount.insert(nameKey, c);
        if (c == 1) m_uniqueLocalType.insert(nameKey, decl.type);
        else m_uniqueLocalType.remove(nameKey);
        m_dimensionsResolved = false;   // 新声明还没求值过维数
        return DeclStatus::Added;
    }
    const auto existing = m_globals.constFind(nameKey);
    if (existing != m_globals.constEnd()) {
        return sameDeclaration(existing.value(), decl) ? DeclStatus::DuplicateSame
                                                       : DeclStatus::Conflict;
    }
    m_globals.insert(nameKey, decl);
    if (decl.isConst && decl.type == OperandType::Float) m_hasFloatConst = true;
    if (decl.isCharaData && !m_charaData.contains(nameKey))
        m_charaData.insert(nameKey, decl);
    if (!decl.sourceScript.isEmpty())
        m_globalNamesBySource[decl.sourceScript].insert(nameKey);
    m_dimensionsResolved = false;   // 新声明还没求值过维数
    return DeclStatus::Added;
}

bool VariableTable::add(const VariableDecl& decl) {
    return addChecked(decl) == DeclStatus::Added;
}

const VariableDecl* VariableTable::find(const QString& name, const QString& scopeKey) const {
    const QString normalized = nk(name);
    if (!scopeKey.isEmpty()) {
        const auto scopeOf = [this](const QString& key) -> const QHash<QString, VariableDecl>* {
            const auto fit = m_locals.constFind(key);
            return fit == m_locals.constEnd() ? nullptr : &fit.value();
        };
        if (const auto* fmap = scopeOf(scopeKey)) {
            const auto it = fmap->constFind(normalized);
            if (it != fmap->constEnd()) return &it.value();
        } else if (const auto upper = m_localScopeByUpper.constFind(scopeKey);
                   upper != m_localScopeByUpper.constEnd()) {
            // 存储键的段身份部分是大写形态（makePrivateStorageKey）：按原文再查一次
            if (const auto* fmap = scopeOf(upper.value())) {
                const auto it = fmap->constFind(normalized);
                if (it != fmap->constEnd()) return &it.value();
            }
        }
    }
    const auto it = m_globals.constFind(normalized);
    return it == m_globals.constEnd() ? nullptr : &it.value();
}

const VariableDecl* VariableTable::findCharaData(const QString& name) const {
    const auto it = m_charaData.constFind(nk(name));
    return it == m_charaData.constEnd() ? nullptr : &it.value();
}

bool VariableTable::contains(const QString& name) const {
    return m_globals.contains(nk(name)) || m_localNameCount.contains(nk(name));
}

bool VariableTable::isPrivateOnlyName(const QString& name) const {
    const QString n = nk(name);
    return !m_globals.contains(n) && m_localNameCount.contains(n);
}

OperandType VariableTable::typeOf(const QString& name, const QString& scopeKey) const {
    if (const VariableDecl* d = find(name, scopeKey)) {
        return d->type;
    }
    if (scopeKey.isEmpty()) {
        // 无上下文：仅当该名字在全表局部中唯一出现时才采用（O(1) 反向索引）
        const OperandType local = m_uniqueLocalType.value(nk(name), OperandType::Unknown);
        if (isKnown(local)) return local;
    }
    // 用户未声明 -> 回退到系统变量表（FLAG/CFLAG/RESULTS/GLOBALS/…）
    return sysvar::systemVariableTypeDyn(name.toStdString());
}

QString VariableTable::baseName(const QString& lvalueText) {
    // 与 `#DIM` 的变量名规则无关：这里只切「引用文本」，不判断名字是否合法
    //（合法性由表达式解析器/声明登记判定）。
    int end = 0;
    while (end < lvalueText.size()) {
        const QChar c = lvalueText.at(end);
        if (c.isSpace() || c == QLatin1Char(':') || c == QLatin1Char('[')
            || c == QLatin1Char('(') || c == QLatin1Char('=')) {
            break;
        }
        ++end;
    }
    return lvalueText.left(end).trimmed();
}

int VariableTable::count() const {
    int n = m_globals.size();
    for (const auto& f : m_locals) n += f.size();
    return n;
}

QList<VariableDecl> VariableTable::declarations() const {
    QList<VariableDecl> out;
    out.reserve(count());
    for (const auto& d : m_globals) out.append(d);
    for (const auto& f : m_locals) {
        for (const auto& d : f) out.append(d);
    }
    return out;
}

// declarations() 的缓存版：重建一次是 18515 项（每项带 QString/QList 成员），
// saveShapes() 在一次存/读档里要调 2~4 次、resetForNewGame/applyBinarySave
// 各一次 —— 全部按引用共享。缓存失效点与 m_localsRefCache 相同
// （clear / 维数定稿），只允许装载完成后使用。
const QList<VariableDecl>& VariableTable::declarationsRef() const {
    if (m_declarationsCache.isEmpty()) m_declarationsCache = declarations();
    return m_declarationsCache;
}

QList<VariableDecl> VariableTable::localsOf(const QString& scopeKey) const {
    QList<VariableDecl> out;
    const auto it = m_locals.constFind(scopeKey);
    if (it != m_locals.constEnd()) {
        for (const VariableDecl& d : it.value()) out.append(d);
    }
    return out;
}

void VariableTable::rebuildLocalIndexes() {
    m_localScopeByUpper.clear();
    m_localNameCount.clear();
    m_uniqueLocalType.clear();
    for (auto it = m_locals.constBegin(); it != m_locals.constEnd(); ++it) {
        m_localScopeByUpper.insert(it.key().toUpper(), it.key());
        for (auto decl = it.value().constBegin(); decl != it.value().constEnd(); ++decl) {
            const QString key = nk(decl.key());
            const int count = m_localNameCount.value(key, 0) + 1;
            m_localNameCount.insert(key, count);
            if (count == 1) m_uniqueLocalType.insert(key, decl.value().type);
            else m_uniqueLocalType.remove(key);
        }
    }
}

void VariableTable::rebuildCharaDataIndex() {
    m_charaData.clear();
    for (auto it = m_globals.constBegin(); it != m_globals.constEnd(); ++it) {
        if (it.value().isCharaData) m_charaData.insert(it.key(), it.value());
    }
    for (auto scopes = m_locals.constBegin(); scopes != m_locals.constEnd(); ++scopes) {
        for (auto it = scopes.value().constBegin(); it != scopes.value().constEnd(); ++it) {
            if (it.value().isCharaData && !m_charaData.contains(it.key()))
                m_charaData.insert(it.key(), it.value());
        }
    }
}

void VariableTable::removeGlobalDeclarationsFrom(const QString& sourceScript) {
    if (sourceScript.isEmpty()) return;
    const auto names = m_globalNamesBySource.take(sourceScript);
    if (names.isEmpty()) return;
    for (const QString& name : names) {
        m_globals.remove(name);
        m_constInt[QString()].remove(name);
        m_constArray[QString()].remove(name);
        m_constStrArray[QString()].remove(name);
        m_constStr[QString()].remove(name);
    }
    rebuildCharaDataIndex();
    m_declarationsCache.clear();
    m_dimensionsResolved = false;
}

void VariableTable::removeLocalScope(const QString& scopeKey) {
    if (scopeKey.isEmpty()) return;
    const auto it = m_locals.find(scopeKey);
    if (it == m_locals.end()) return;
    m_locals.erase(it);
    const QString owner = nk(scopeKey);
    m_constInt.remove(owner);
    m_constArray.remove(owner);
    m_constStrArray.remove(owner);
    m_constStr.remove(owner);
    rebuildLocalIndexes();
    rebuildCharaDataIndex();
    m_localsRefCache.clear();
    m_localNamesRefCache.clear();
    m_declarationsCache.clear();
    m_dimensionsResolved = false;
}

const QList<VariableDecl>& VariableTable::localsOfRef(const QString& scopeKey) const {
    static const QList<VariableDecl> kEmpty;
    const QString& key = scopeKey;
    const auto it = m_localsRefCache.constFind(key);
    if (it != m_localsRefCache.constEnd()) return it.value();
    const QList<VariableDecl> decls = localsOf(scopeKey);
    if (decls.isEmpty()) return kEmpty;
    return *m_localsRefCache.insert(key, decls);
}

const QStringList& VariableTable::localNamesOfRef(const QString& scopeKey) const {
    static const QStringList kEmpty;
    const QString& key = scopeKey;
    const auto it = m_localNamesRefCache.constFind(key);
    if (it != m_localNamesRefCache.constEnd()) return it.value();
    QStringList names;
    for (const VariableDecl& decl : localsOfRef(scopeKey))
        if (!decl.isConst) names.append(decl.name);
    return *m_localNamesRefCache.insert(key, names);
}

// 装载期一次性建表：m_locals（声明）是唯一事实来源。
// 键/值的规范化与旧路径**逐字节一致**：旧 setPrivateScope 用 toUpper() 做名字键、
// 用 makePrivateStorageKey(fkey, name) 做值，这里同样走 toUpper()/唯一构造点。
// 与 localNamesOfRef 同一过滤口径（跳过 CONST）：常量由常数表取值，不是存储槽。
VariableTable::PrivateNameTable VariableTable::buildPrivateNameTable() const {
    PrivateNameTable table;
    table.reserve(m_locals.size());
    for (auto it = m_locals.constBegin(); it != m_locals.constEnd(); ++it) {
        const QString& function = it.key();   // m_locals 的键已是规范化（大写）形式
        QHash<QString, QString> names;
        names.reserve(it.value().size());
        for (const VariableDecl& decl : it.value()) {
            if (decl.isConst) continue;
            names.insert(decl.name.toUpper(),
                         eravar::makePrivateStorageKey(function, decl.name));   // function 已是段身份文本
        }
        // 全是 CONST 的函数没有存储槽：不建空表（查询侧 miss 与空表结果相同）。
        if (names.isEmpty()) continue;
        table.insert(eravar::internName(function), names);
    }
    return table;
}

void VariableTable::clear() {
    m_extensions = {};
    m_macroNames.clear();
    m_refMethodNames.clear();
    m_constInt.clear();
    m_constArray.clear();
    m_constStrArray.clear();
    m_constStr.clear();
    m_dimEvaluator = {};
    m_dimensionsResolved = false;
    m_hasFloatConst = false;   // 表已空，浮点常量的唯一来源（decl）也随之消失
    m_globals.clear();
    m_globalNamesBySource.clear();
    m_locals.clear();
    m_localScopeByUpper.clear();
    m_charaData.clear();
    m_localNameCount.clear();
    m_uniqueLocalType.clear();
    m_localsRefCache.clear();
    m_localNamesRefCache.clear();
    m_declarationsCache.clear();
}

void VariableTable::applyTypes(ExpressionNode& node, const VariableTable& table,
                               const QString& function, const QSet<QString>* paramNames,
                               const ConstantIndexEvaluator& evalConst, bool* needsScope) {
    // 常量名查询器在**一趟定型**里只建一次（captures 是引用，寿命覆盖整趟）。
    // 没有求值器时完全不建（不产生每节点的 std::function 分配）。
    static const indexbounds::ConstNameResolver kNoConstNames;
    if (!evalConst) {
        walkApply(node, table, function, paramNames, evalConst, kNoConstNames, needsScope);
        return;
    }
    const indexbounds::ConstNameResolver resolveConst =
        [&table, &function](const QString& name) -> std::optional<qint64> {
        qint64 v = 0;
        if (table.constInt(name, v, function)) return v;
        return std::nullopt;
    };
    walkApply(node, table, function, paramNames, evalConst, resolveConst, needsScope);
}

// ---------------------------------------------------------------------------
// 常数（#DIM CONST）与维数求值
//
// 常数与变量一样分广域/局部（见 variable_table.h 的说明）：函数内的
// `#DIM CONST X` 是该函数的私有常量，只有在本函数内可见。
// ---------------------------------------------------------------------------
bool VariableTable::shadowedByVariable(const QString& name, const QString& scope) const {
    // 本作用域声明的同名**可写变量**遮蔽同名常量。
    // C# IdentifierDictionary.GetVariableToken() 正是先查
    // `line.ParentLabelLine.GetPrivateVariable(key)`（当前函数的私有变量表），
    // 命中就直接返回——私有变量优先于任何同名常量。
    const VariableDecl* d = find(name, scope);
    return d && !d->isConst;
}

template <typename T>
const T* VariableTable::findScopedConst(const QHash<QString, QHash<QString, T>>& store,
                                        const QString& name, const QString& scope) const {
    // 空表先退。标量常量探查在**每次**变量读上都跑：实测一次 bench_script_flow 里
    // readConst 的 m_constProvider -> constantValue() 跑了 6 400 000 次，每次都串了
    // constInt(m_constInt) + constStr(m_constStr) 两张表 ≈ 12 800 000 条下面的链。
    // 链身：shadowedByVariable（= 又一次 VariableTable::find：nk + m_locals + m_globals）
    // → nk(name) → [有私有域时] scope.toUpper()（每次一个临时 QString）+ m_localScopeByUpper
    // + nk(owner) → store 外层哈希 → 内层哈希；只有广域那一半时是 外层 constFind(空键) + 内层。
    // `store` 是四类常量表之一（m_constInt / m_constStr / m_constArray / m_constStrArray，
    // 各自独立按 #DIM CONST 的**类型**登记）：表为空时这条链无论怎么走都只能返回 nullptr。
    // 未用 `#DIM CONST` 的语料（以及只用了其中某一类的语料）因此一次哈希都不付。
    // 另注：arrayChecker 那 8 000 048 次走 resolveNamedArraySize()，它**先 find()**、
    // 不是 const 声明就返回 0，根本不进本函数 —— 那部分空转由 resolveNamedArraySize
    // 自己的三源判据（m_constArray / m_constStrArray 皆空且无浮点常量声明）挡在门口，
    // 不在这里；真实语料上标量常量也会进 m_constArray，那一档要靠声明表 id 索引。
    if (store.isEmpty()) return nullptr;
    if (shadowedByVariable(name, scope)) return nullptr;
    const QString n = nk(name);
    // 1) 当前作用域的私有常量
    if (!scope.isEmpty()) {
        const auto canonical = m_localScopeByUpper.constFind(scope.toUpper());
        const QString owner = canonical == m_localScopeByUpper.constEnd() ? scope : canonical.value();
        const auto sit = store.constFind(nk(owner));
        if (sit != store.constEnd()) {
            const auto it = sit.value().constFind(n);
            if (it != sit.value().constEnd()) return &it.value();
        }
    }
    // 2) 广域常量（处处可见）
    const auto git = store.constFind(QString());
    if (git != store.constEnd()) {
        const auto it = git.value().constFind(n);
        if (it != git.value().constEnd()) return &it.value();
    }
    return nullptr;
}

void VariableTable::setConstInt(const QString& name, qint64 value, const QString& owner) {
    if (!name.isEmpty()) m_constInt[nk(owner)][nk(name)] = value;
}

void VariableTable::setConstStr(const QString& name, const QString& value, const QString& owner) {
    if (!name.isEmpty()) m_constStr[nk(owner)][nk(name)] = value;
}

bool VariableTable::constInt(const QString& name, qint64& out, const QString& scope) const {
    if (const qint64* v = findScopedConst(m_constInt, name, scope)) { out = *v; return true; }
    return false;
}

bool VariableTable::constStr(const QString& name, QString& out, const QString& scope) const {
    if (const QString* v = findScopedConst(m_constStr, name, scope)) { out = *v; return true; }
    return false;
}

QVariant VariableTable::constantValue(const QString& name, const QString& scope) const {
    qint64 iv = 0;
    if (constInt(name, iv, scope)) return QVariant::fromValue<qint64>(iv);
    QString sv;
    if (constStr(name, sv, scope)) return QVariant(sv);
    // 尾部这次按名 find() 只为浮点常量服务（整/串常量在上面两张表里已经查完）：
    // 没登记过浮点常量声明时它注定返回无效值，跳过。实测一次 bench_script_flow
    // 里本函数被调 6 400 000 次，尾部 find() 每次都落空。
    if (!m_hasFloatConst) return QVariant();
    if (const auto* d = find(name, scope); d && d->isConst && d->type == OperandType::Float
        && d->defaultFloat.size() == 1) return QVariant(d->defaultFloat.first());
    return QVariant();
}

bool VariableTable::evalDim(const QString& expr, int& out, const QString& scope) const {
    bool ok = false;
    const int v = expr.toInt(&ok);
    if (ok) {
        out = v;
        return true;
    }
    // 常数名（#DIM CONST name = value）—— 与维数声明同作用域才可见
    qint64 cv = 0;
    if (constInt(expr, cv, scope)) {
        out = static_cast<int>(cv);
        return true;
    }
    // 兜底：交给求值器做完整的常量折叠（`CLASS_NUM + 1` / `MAXBASE - 1` …）。
    // 由 EraParseTable 在常量表就绪后注入；未注入时保持旧行为（记 0）。
    if (m_dimEvaluator) {
        const qint64 v64 = m_dimEvaluator(expr, scope);
        if (v64 > 0 && v64 <= std::numeric_limits<int>::max()) {
            out = static_cast<int>(v64);
            return true;
        }
    }
    return false;
}

void VariableTable::resolveDimensions() {
    // 装载期几何：维数 -> strides 只在这里算一次。运行期（VariableStorage 的
    // 多维容器、越界判定、VARSIZE）只读，不重新推导。
    const auto geometry = [](VariableDecl& d) {
        d.strides.clear();
        d.elementCount = 0;
        if (d.isReference) return;          // REF 没有自己的数组（别名目标才算）
        if (d.lengths.isEmpty()) { d.elementCount = 1; return; }
        qint64 total = 1;
        for (int n : d.lengths) {
            if (n <= 0) return;             // 维数未定稿：不分配、不注册形状
            // Check before multiplying: the declaration budget is shared by every
            // storage entry point, and avoids qint64 wraparound.
            if (total > erasave::kMaxVariableElements / n) return;
            total *= n;
        }
        d.elementCount = total;
        if (d.lengths.size() >= 2) {
            d.strides.resize(d.lengths.size());
            qint64 acc = 1;                 // 最后一维连续
            for (int i = d.lengths.size() - 1; i >= 0; --i) {
                if (acc > erasave::kMaxVariableElements / d.lengths.at(i)
                    || acc > std::numeric_limits<int>::max()) {
                    d.strides.clear();
                    d.elementCount = 0;
                    return;
                }
                d.strides[i] = int(acc);
                acc *= d.lengths.at(i);
            }
        }
    };
    const auto fix = [this, &geometry](VariableDecl& d, const QString& scope) {
        if (!d.lengthExprs.isEmpty()) {
            QList<int> lengths;
            lengths.reserve(d.lengthExprs.size());
            for (const QString& e : d.lengthExprs) {
                int v = 0;
                if (evalDim(e, v, scope) && v > 0) lengths.append(v);
                else lengths.append(0);   // 仍未知
            }
            d.lengths = lengths;
            d.dimension = lengths.isEmpty() ? 1 : lengths.size();
        }
        geometry(d);
    };

    m_dimensionsResolved = false;  // VARSIZE must read live shapes during re-resolution.
    for (auto& d : m_globals) fix(d, QString());
    for (auto it = m_locals.begin(); it != m_locals.end(); ++it) {
        // 局部声明的维数在**本函数**作用域内求值（可引用本函数的私有常量）
        for (auto& d : it.value()) fix(d, it.key());
    }
    m_localsRefCache.clear();   // 维数已重写，丢弃 localsOfRef 缓存
    m_localNamesRefCache.clear();
    m_declarationsCache.clear();
    m_dimensionsResolved = true;
    qDebug() << "[parse] 变量维数求值：全局" << m_globals.size() << "局部作用域" << m_locals.size()
             << "常量" << constCount() << "常量数组" << m_constArray.size();
}

void VariableTable::setConstArray(const QString& name, const QList<qint64>& values, const QString& owner)
{
    if (name.isEmpty()) return;
    m_constArray[nk(owner)][nk(name)] = values;
    // 只有**单元素**常量才当作标量常数参与表达式折叠（`#DIM CONST W = 12`）。
    // 多元素常量数组（`#DIM CONST K17C_RTF = 0,1p0,…`）**不**折叠：把整数组名
    // 折成首个元素会让 `FINDELEMENT(K17C_RTF, v)` 之类「把数组本身当变量用」的
    // 调用变成「实得表达式」，也会掩盖真正的下标缺失。数组访问走 constArrayAt()。
    if (values.size() == 1) m_constInt[nk(owner)][nk(name)] = values.first();
}

bool VariableTable::constArrayAt(const QString& name, int index, qint64& out, const QString& scope) const
{
    const QList<qint64>* vals = findScopedConst(m_constArray, name, scope);
    if (!vals || index < 0 || index >= vals->size()) return false;
    out = vals->at(index);
    return true;
}

int VariableTable::constArraySize(const QString& name, const QString& scope) const
{
    const QList<qint64>* vals = findScopedConst(m_constArray, name, scope);
    return vals ? vals->size() : 0;
}

void VariableTable::setConstStrArray(const QString& name, const QStringList& values, const QString& owner)
{
    if (!name.isEmpty() && !values.isEmpty()) m_constStrArray[nk(owner)][nk(name)] = values;
}

bool VariableTable::constStrArrayAt(const QString& name, int index, QString& out, const QString& scope) const
{
    const QStringList* vals = findScopedConst(m_constStrArray, name, scope);
    if (!vals || index < 0 || index >= vals->size()) return false;
    out = vals->at(index);
    return true;
}

int VariableTable::constStrArraySize(const QString& name, const QString& scope) const
{
    const QStringList* vals = findScopedConst(m_constStrArray, name, scope);
    return vals ? vals->size() : 0;
}

bool VariableTable::resolveNamedElement(const QString& name, int index, OperandType type,
                                         QVariant& out, const QString& scope) const
{
    const VariableDecl* decl = find(name, scope);
    if (!decl || !decl->isConst) return false;
    if (type == OperandType::Float && decl->type == OperandType::Float) {
        if (index < 0 || index >= decl->defaultFloat.size()) return false;
        out = QVariant(decl->defaultFloat.at(index));
        return true;
    }
    if (type == OperandType::Str) {
        QString value;
        if (!constStrArrayAt(name, index, value, scope)) return false;
        out = value;
        return true;
    }
    if (type == OperandType::Int) {
        qint64 value = 0;
        if (!constArrayAt(name, index, value, scope)) return false;
        out = QVariant::fromValue(value);
        return true;
    }
    return false;
}

int VariableTable::resolveNamedArraySize(const QString& name, const QString& scope) const
{
    // 空表先退，判据见头文件 mayHaveConst()：本函数的返回值只可能来自三处
    //   ① m_constArray 里的整数常量数组（constArraySize）
    //   ② m_constStrArray 里的字符串常量数组（constStrArraySize）
    //   ③ decl->type == Float 时的 decl->defaultFloat.size()
    // 三处全空时，开头那次按名 find() 无论查到什么声明、是不是 const，结果都
    // 只能回到 0 —— 于是整趟查表（nk + m_locals + m_globals 两次哈希）跳过。
    // 实测一次 bench_script_flow 里本函数被 arrayChecker 调 8 000 048 次，全部只为拿到 0。
    // **注意判据在真实语料上通常不成立**：标量 `#DIM CONST X = 1` 也会经 setConstArray()
    // 落进 m_constArray（declaration_scan.cpp:460/477 把折叠出的初值一律走 setConstArray，
    // 只有 size==1 时才额外补一份 m_constInt），所以 `无名深潜` 那 1969 条标量常量让
    // m_constArray 非空 —— 那条语料上被本判据消掉的只有 ③（浮点侧，无人使用
    // `#DIMF CONST`）。真正把数组侧空转消干净要靠声明表的 id 索引。
    if (m_constArray.isEmpty() && m_constStrArray.isEmpty() && !m_hasFloatConst) return 0;
    const VariableDecl* decl = find(name, scope);
    if (!decl || !decl->isConst) return 0;
    if (decl->type == OperandType::Float) return int(decl->defaultFloat.size());
    const int intSize = constArraySize(name, scope);
    return intSize > 0 ? intSize : constStrArraySize(name, scope);
}

int VariableTable::constCount() const {
    int n = 0;
    for (auto it = m_constInt.constBegin(); it != m_constInt.constEnd(); ++it) n += it.value().size();
    for (auto it = m_constStr.constBegin(); it != m_constStr.constEnd(); ++it) n += it.value().size();
    return n;
}
