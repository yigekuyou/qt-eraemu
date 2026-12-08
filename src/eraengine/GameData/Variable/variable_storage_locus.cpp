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

// 名字（或已解析的键）-> 槽位：访问描述符、locus、绑定与槽读写。

#include "variable_storage.h"

#include "ast/model/expression_ast.h"
#include "expression_ir.h"
#include "variable_storage_detail.h"
#include "ast/tables/system_variables.h"

#include <QSet>

#include <algorithm>
#include <limits>

using eravar::detail::isPlainSystemStringArray;

// ================= 名字级整数访问（唯一实现） =================
// 维数来源：已解析键的声明、内建多维 token、注入的 provider，最后回落到形状表。
// provider 对无脚本声明的内建 CSV 数组可能只返回默认值 1，不能覆盖 token 的维数。
int VariableStorage::intDimension(const QString &name) const
{
        // REF aliases carry their target's storage key across function scopes.
        // Its declaration owns the shape; a caller-scoped provider may only see
        // the REF placeholder (or return its default dimension of one).
        // A resolved REF key must use the target declaration, not the
        // caller's placeholder. Builtin default sizes are not declarations:
        // standalone clients can install geometry/provider facts for names
        // such as Z, whose default metadata happens to describe a 1D array.
        if (m_saveVariableTable) {
            QString targetScope, targetName;
            eravar::splitPrivateStorageKey(name, targetScope, targetName);
            if (const auto* declaration = m_saveVariableTable->find(targetName, targetScope))
                return qBound(1, declaration->dimension, 3);
        }
        const auto builtin = sysvar::systemVariableMetadataDyn(name.toStdString());
        if (!builtin.characterData && builtin.dimension >= 2)
            return builtin.dimension;
		if (m_intDimProvider) {
				const int d = m_intDimProvider(name);
				if (d >= 1 && d <= 3) return d;
		}
        const ArrayShape shape = shapeOfKey(name);
        if (!shape.lengths.isEmpty()) return qBound(1, int(shape.lengths.size()), 3);
		if (isVariable3D(name)) return 3;
		if (isVariable2D(name)) return 2;
		return 1;
}

void VariableStorage::installPrivateScopeTable(
    QHash<eravar::ScopeId, QHash<QString, QString>> table)
{
    m_privateNames = std::move(table);
    m_privateTableInstalled = true;
    ++m_bindingRevision;
    QSet<QString> keys = sysvar::systemStorageNames();
    keys.insert(QStringLiteral("LOCAL"));
    keys.insert(QStringLiteral("ARG"));
    keys.insert(QStringLiteral("LOCALS"));
    keys.insert(QStringLiteral("ARGS"));
    keys.insert(QStringLiteral("LOCALF"));
    keys.insert(QStringLiteral("ARGF"));
    for (const auto& names : std::as_const(m_privateNames))
        for (const QString& key : names) keys.insert(key);
    if (m_saveVariableTable) {
        for (const auto& d : m_saveVariableTable->declarationsRef()) {
            const auto access = resolveVariableAccess(d.name, &d, d.isArg, d.isCharaData, d.isConst);
            keys.insert(access.key.name ? eravar::storageKeyOf(access.key) : eraUpperKey(d.name));
        }
    }
    // Compile against the new declarations, not descriptors from an earlier
    // script load. This is the load boundary, never a runtime frame operation.
    m_compiledSlots.clear();
    QHash<QString, CompiledSlot> compiled;
    for (const auto& key : keys)
        compiled.insert(key, {accessForStorageKey(key), declaredShapeOfKey(key), typeForStorageKey(key)});
    m_compiledSlots = std::move(compiled);
}

VariableStorage::VariableAccess VariableStorage::accessForStorageKey(const QString& key) const
{
        if (const auto it = m_compiledSlots.constFind(key); it != m_compiledSlots.constEnd())
            return it->access;
        QString declarationScope, declarationName;
        eravar::splitPrivateStorageKey(key, declarationScope, declarationName);
        const VariableDecl* declaration = m_saveVariableTable
            ? m_saveVariableTable->find(declarationName, declarationScope) : nullptr;
        // Standalone storage clients may install private names without a script
        // declaration table. Supply that same identity to the shared classifier.
        VariableDecl privateDeclaration;
        if (!declaration && !declarationScope.isEmpty()) {
            privateDeclaration.name = declarationName;
            privateDeclaration.scope = VarScope::Local;
            privateDeclaration.scopeKey = declarationScope;
            privateDeclaration.type = OperandType::Int;
            privateDeclaration.dimension = 1;
            declaration = &privateDeclaration;
        }
        return resolveVariableAccess(declarationName, declaration, false,
            isCharaDataVariable(key), false);
}

VariableStorage::VariableAccess VariableStorage::resolveReadIdentity(
    const QString& name, eravar::ScopeId scope) const
{
    // Both identity probes use empty indices, so even string value parameters
    // win here. The final indexed read must resolve its own live binding.
    if (hasParameter(name)) return {VariableNode::AccessKind::Param, {}};
    return accessForStorageKey(storageName(name, scope));
}

OperandType VariableStorage::typeForStorageKey(const QString& key) const
{
    if (const auto it = m_compiledSlots.constFind(key); it != m_compiledSlots.constEnd())
        return it->elementType;
    QString scope, name;
    eravar::splitPrivateStorageKey(key, scope, name);
    if (m_saveVariableTable) {
        if (const auto* d = m_saveVariableTable->find(name, scope)) return d->type;
        if (const auto* d = m_saveVariableTable->findCharaData(name)) return d->type;
    }
    if (isCharaDataVariable(key))
        return isCharaDataString(key) ? OperandType::Str : OperandType::Int;
    // Host-installed private names must never inherit a builtin's type.
    if (!scope.isEmpty()) return OperandType::Unknown;
    return sysvar::systemVariableTypeDyn(name.toStdString());
}

VariableStorage::IntLocus VariableStorage::resolveIntLocus(const QString& name, const QString& key,
                                                           const QList<int>& indices, VariableAccess access,
                                                           int boundRank) const
{
        IntLocus l;
        l.e0 = indices.value(0);
        l.key = key;
        using Kind = VariableNode::AccessKind;
        switch (access.kind) {
        case Kind::Chara: {
            if (isCharaDataString(l.key)) {
                l.kind = IntLocusKind::CharaStrAsInt;
                return l;
            }
            QList<int> elems;
            reduceCharaArgs(l.key, indices, l.charaId, elems);
            if (l.charaId < 0) l.charaId = -1;
            l.e0 = elems.value(0);
            l.e1 = elems.value(1);
            l.kind = charaDataDimension(l.key) >= 2
                ? IntLocusKind::CharaInt2D : IntLocusKind::CharaInt1D;
            return l;
        }
        case Kind::ArgSlot: l.kind = IntLocusKind::Arg; return l;
        case Kind::LocalSlot: l.kind = IntLocusKind::Local; return l;
        case Kind::ArgStr:
        case Kind::LocalStr: l.kind = IntLocusKind::StringSlot; return l;
        case Kind::System: l.kind = IntLocusKind::System; return l;
        case Kind::Pseudo:
            if (l.key == QLatin1String("LASTLOAD_NO") || l.key == QLatin1String("LASTLOAD_VERSION")) {
                l.kind = IntLocusKind::System;
                return l;
            }
            if (l.key == QLatin1String("RESULTS")) {
                l.kind = IntLocusKind::StringSlot;
                return l;
            }
            break;
        default: break;
        }
        if (access.kind == Kind::GlobalInt1 && !access.key.isPrivate() && !m_localAliases.isEmpty()) {
            const int alias = localAliasIndex(name);
            if (alias >= 0) { l.e0 = alias; l.kind = IntLocusKind::Local; return l; }
        }
		// 7) / 8) 声明维数 >= 2 且给了 >= 2 个下标 -> 2D/3D；否则全局 1D
		//         （旧 writeLhs 的同款判定：1D 声明给多下标时只取第 0 个）。
		int dim = 1;
		if (indices.size() >= 2) dim = boundRank ? boundRank : intDimension(l.key);
		if (indices.size() >= 2 && dim >= 2) {
				if (indices.size() >= 3 && dim >= 3) {
						l.e0 = indices.at(0);
						l.e1 = indices.at(1);
						l.e2 = indices.at(2);
						l.kind = IntLocusKind::Global3D;
				} else {
						l.e0 = indices.at(0);
						l.e1 = indices.at(1);
						l.kind = IntLocusKind::Global2D;
				}
				return l;
		}
		l.kind = IntLocusKind::Global1D;
		return l;
}

VariableStorage::StrLocus VariableStorage::resolveStrLocus(const QString& key,
                                                           const QList<int>& indices,
                                                           const VariableAccess* access) const
{
        StrLocus l;
        l.key = key;
        l.x = indices.value(0);
        if (l.x < 0 || indices.value(1) < 0 || indices.value(2) < 0) {
            l.kind = StrLocusKind::NegativeIndex;
            return l;
        }
        const auto kind = access ? access->kind : accessForStorageKey(key).kind;
        using Kind = VariableNode::AccessKind;
        switch (kind) {
        case Kind::LocalStr: l.kind = StrLocusKind::LocalStr; return l;
        case Kind::ArgStr: l.kind = StrLocusKind::ArgStr; return l;
        case Kind::Pseudo:
            if (l.key == QLatin1String("WINDOW_TITLE")) {
                l.kind = indices.isEmpty() ? StrLocusKind::WindowTitle : StrLocusKind::NegativeIndex;
                return l;
            }
            if (l.key == QLatin1String("SAVEDATA_TEXT")) {
                l.kind = StrLocusKind::SavedataText;
                return l;
            }
            break;
        case Kind::Chara:
            if (isCharaDataString(l.key)) {
                int character = 0;
                reduceCharaArgs(l.key, indices, character, l.elements);
                l.charaSlot = (character >= 0 && !(character < m_charaList.size()
                    && m_charaList.value(character) < 0)) ? character : -1;
                l.kind = StrLocusKind::CharaStr;
                return l;
            }
            break;
        default: break;
        }

		// 7) 普通扁平槽：1D 与多维共用一条序列（取址在 readStrSlot/writeStrSlot）。
		l.kind = StrLocusKind::GlobalStr;
		return l;
}

FlatStringValue VariableStorage::readStrLocus(const StrLocus &locus,
                                              const QList<int> &indices) const
{
		// 穷尽所有 kind（无 default）：漏一个 case 在 -Wswitch + -Werror 下编译失败。
		switch (locus.kind) {
		case StrLocusKind::NegativeIndex: return {};
		case StrLocusKind::LocalStr:      return m_localStrVars.value(locus.x);
		case StrLocusKind::ArgStr:        return m_argStrVars.value(locus.x);
        case StrLocusKind::WindowTitle:   return FlatStringValue(m_windowTitle);
		case StrLocusKind::SavedataText:  return m_systemStrVars.value(locus.key);
		case StrLocusKind::CharaStr:
				if (locus.charaSlot < 0) return {};
				return readCharaStrSlot(locus.key, locus.charaSlot, locus.elements);
		case StrLocusKind::GlobalStr:     return readStrSlot(locus.key, indices);
		}
		return {};   // 编译器兜底：switch 已穷尽所有枚举值
}

const QList<qint64>* VariableStorage::systemIntCells(const QString& key) const
{
    if (key == QLatin1String("DAY")) return &m_day;
    if (key == QLatin1String("MONEY")) return &m_money;
    if (key == QLatin1String("TIME")) return &m_time;
    if (key == QLatin1String("ITEM")) return &m_item;
    if (key == QLatin1String("ITEMSALES")) return &m_itemsales;
    if (key == QLatin1String("ITEMPRICE")) return &m_itemprice;
    if (key == QLatin1String("NOITEM")) return &m_noitem;
    if (key == QLatin1String("BOUGHT")) return &m_bought;
    if (key == QLatin1String("PBAND")) return &m_pband;
    if (key == QLatin1String("FLAG")) return &m_flag;
    if (key == QLatin1String("TFLAG")) return &m_tflag;
    if (key == QLatin1String("TARGET")) return &m_target;
    if (key == QLatin1String("MASTER")) return &m_master;
    if (key == QLatin1String("PLAYER")) return &m_player;
    if (key == QLatin1String("ASSI")) return &m_assi;
    if (key == QLatin1String("ASSIPLAY")) return &m_assiplay;
    if (key == QLatin1String("UP")) return &m_up;
    if (key == QLatin1String("DOWN")) return &m_down;
    if (key == QLatin1String("LOSEBASE")) return &m_losebase;
    if (key == QLatin1String("PALAMLV")) return &m_palamlv;
    if (key == QLatin1String("EXPLV")) return &m_explv;
    if (key == QLatin1String("EJAC")) return &m_ejac;
    if (key == QLatin1String("PREVCOM")) return &m_prevcom;
    if (key == QLatin1String("SELECTCOM")) return &m_selectcom;
    if (key == QLatin1String("NEXTCOM")) return &m_nextcom;
    if (key == QLatin1String("RESULT")) return &m_result;
    if (key == QLatin1String("COUNT")) return &m_count;
    if (key == QLatin1String("A")) return &m_a;
    if (key == QLatin1String("B")) return &m_b;
    if (key == QLatin1String("C")) return &m_c;
    return nullptr; // Computed tokens (CHARANUM) have no mutable data span.
}

VariableStorage::ResolvedSlot VariableStorage::resolveSlot(
    const QString& name, const QList<int>& indices, eravar::ScopeId scope,
    OperandType type) const
{
    return resolveSlotImpl(name, indices, scope, type, true);
}

VariableStorage::ResolvedSlot VariableStorage::resolveCell(
    const QString& name, const QList<int>& indices, eravar::ScopeId scope,
    OperandType type) const
{
    if (!m_references.isEmpty()) {
        QString scratch;
        const auto& upper = eraUpperKey(name, scratch);
        const auto ref = m_references.constFind(upper);
        if (ref != m_references.cend() && ref->binding && !m_parameters.contains(upper)) {
            const auto& binding = *ref->binding;
            if (binding.storage == this && binding.revision == m_bindingRevision
                && !(binding.kind == VariableNode::AccessKind::GlobalInt1
                     && !binding.resolvedIdentity.isPrivate() && m_localAliases.contains(upper))) {
                if (auto slot = resolveBoundCell(binding, boundOffset(binding, indices), type))
                    return std::move(*slot);
            }
        }
    }
    return resolveSlotImpl(name, indices, scope, type, false);
}

void VariableStorage::setReference(const QString& name, const QString& targetStorage)
{
    const auto access = accessForStorageKey(targetStorage);
    m_references.insert(eraUpperKey(name), ReferenceTarget{targetStorage,
        bindStorageKey(targetStorage, access, access.key, typeForStorageKey(targetStorage))});
    noteFrameNamesChanged();
}

QSharedPointer<const execution::CellBinding> VariableStorage::bindCell(const execution::Variable& node) const
{
    const QString key = node.accessKey.name ? eravar::storageKeyOf(node.accessKey) : eraUpperKey(node.name());
    const auto access = accessForStorageKey(key);
    if (access.kind != node.accessKind) return {};
    const auto type = asNumeric(node.valueType());
    const auto declared = typeForStorageKey(key);
    if (declared != OperandType::Unknown && declared != type) return {};
    return bindStorageKey(key, access, node.accessKey, type);
}

execution::CellBindingSnapshot VariableStorage::snapshotIrBindings() const
{
    execution::CellBindingSnapshot snapshot;
    snapshot.geometryRevision = m_geometryRevision;
    snapshot.cells.reserve(m_compiledSlots.size());
    for (auto it = m_compiledSlots.cbegin(); it != m_compiledSlots.cend(); ++it) {
        const auto type = asNumeric(it->elementType);
        const auto identity = it->access.key;
        auto cell = bindStorageKey(it.key(), it->access, identity, type);
        if (!cell) continue;
        if (identity.name) {
            // The compiled slot must correspond to the canonical storage key.
            if (it.key() == eravar::storageKeyOf(identity)) snapshot.cells.insert(identity.packed(), std::move(cell));
        } else if (it->access.kind == VariableNode::AccessKind::System
                   || (type == OperandType::Float && cell->memberCells)) {
            snapshot.namedCells.insert(it.key(), std::move(cell));
        }
    }
    return snapshot;
}

QSharedPointer<const execution::CellBinding> VariableStorage::bindStorageKey(
    const QString& key, VariableAccess access, eravar::VariableKey identity, OperandType type) const
{
    using Kind = VariableNode::AccessKind;
    if (!isKnown(type) || type == OperandType::Void) return {};
    const void* members = nullptr;
    int rank = 0;
    switch (access.kind) {
    case Kind::System:
        if (type == OperandType::Int) {
            if (!(members = systemIntCells(key))) return {};
            break;
        }
        // 系统**字符串**数组（GLOBALS / STR / TSTR / SAVESTR）没有成员槽：它们和
        // 全局串一样落在 m_strSlots 的扁平序列上（动态路径 resolveStrLocus 的
        // GlobalStr 分支）。此前这里只给 Int 建绑定，于是这四个名字的每次读写都要
        // 走「按名解析 -> 存储键 -> 槽位」整条链，而整型系统变量走绑定直取 ——
        // 这就是全局串比局部串慢一个数量级的原因。
        if (type != OperandType::Str || !isPlainSystemStringArray(key)) return {};
        break;
    case Kind::LocalSlot:
    case Kind::ArgSlot:
        if (type == OperandType::Float) {
            if (key == QLatin1String("LOCALF")) members = &m_localFloatVars;
            else if (key == QLatin1String("ARGF")) members = &m_argFloatVars;
            else return {};
        } else if (type == OperandType::Int)
            members = access.kind == Kind::LocalSlot ? &m_localIntVars : &m_argIntVars;
        else return {};
        break;
    case Kind::LocalStr: members = &m_localStrVars; break;
    case Kind::ArgStr: members = &m_argStrVars; break;
    case Kind::GlobalInt2: rank = 2; break;
    case Kind::GlobalInt3: rank = 3; break;
    case Kind::GlobalInt1: case Kind::GlobalStr1: case Kind::GlobalStr2: case Kind::GlobalStr3:
        break;
    default: return {};
    }
    // 按名遮蔽表里已有的键不能缓存绑定：resolveCell 会退回按名解析，
    // 否则绑定会绕过形参值绑定 / REF 别名 / 局部别名（bindingIsLive 的旧判据）。
    if ((!m_parameters.isEmpty() && m_parameters.contains(key))
        || (!m_references.isEmpty() && m_references.contains(key))
        || (access.kind == Kind::GlobalInt1 && !identity.isPrivate()
            && !m_localAliases.isEmpty() && m_localAliases.contains(key)))
        return {};
    auto binding = QSharedPointer<execution::CellBinding>::create(
        execution::CellBinding{key, identity, access.key, access.kind, type,
                               rank, this, m_bindingRevision, members, {}, 0});
    binding->nameGeneration = m_nameGeneration;
    if (!members) {
        if (const auto geometry = m_geometries.constFind(key); geometry != m_geometries.cend()) {
            binding->geometry = *geometry;
            binding->geometryRevision = m_geometryRevision;
        } else {
            // Creating a lazy geometry here could preempt declared allocation
            // when a host binds a reference before loading the arrays.
            binding->geometryRevision = declaredShapeOfKey(key).dimension() < 2
                ? m_geometryRevision : std::numeric_limits<quint64>::max();
        }
        (void)boundCellArray(*binding);
    }
    return binding;
}

const void* VariableStorage::boundCellArray(const execution::CellBinding& binding) const
{
    if (binding.memberCells) return binding.memberCells;
    if (binding.slotRevision == m_slotRevision && binding.globalCells) return binding.globalCells;
    const auto find = [&](const auto& arrays) -> const void* {
        const auto it = arrays.find(binding.key);
        return it == arrays.end() ? nullptr : &it->second;
    };
    switch (binding.elementType) {
    case OperandType::Int: binding.globalCells = find(m_intSlots); break;
    case OperandType::Float: binding.globalCells = find(m_floatSlots); break;
    case OperandType::Str: binding.globalCells = find(m_strSlots); break;
    default: return nullptr;
    }
    binding.slotRevision = m_slotRevision;
    return binding.globalCells;
}

std::optional<qint64> VariableStorage::boundOffset(const execution::CellBinding& binding, const QList<int>& indices) const
{
    if (binding.memberCells) {
        if (indices.size() <= 1) return indices.value(0);
        return {};
    }
    // Out-of-shape or legacy rank coercions go through the generic resolver.
    if (indices.size() > 1 && binding.elementType != OperandType::Str && indices.size() > binding.rank)
        return {};
    if ((binding.geometry && binding.geometry->authoritative) || binding.geometryRevision == m_geometryRevision)
        return addressOf(binding.geometry ? &*binding.geometry : nullptr, indices);
    ensureGeometry(binding.key);
    const auto geometry = m_geometries.constFind(binding.key);
    return addressOf(geometry == m_geometries.cend() ? nullptr : &*geometry, indices);
}

std::optional<qint64> VariableStorage::bindOffset(const execution::CellBinding& binding, const QList<int>& indices) const
{
    return bindOffsetAtRevision(binding, indices, m_geometryRevision);
}

std::optional<qint64> VariableStorage::bindOffsetAtRevision(
    const execution::CellBinding& binding, const QList<int>& indices, quint64 geometryRevision)
{
    if (binding.memberCells) {
        if (indices.size() <= 1) return indices.value(0);
        return {};
    }
    if (binding.geometry ? !binding.geometry->authoritative : binding.geometryRevision != geometryRevision)
        return {};
    if (indices.size() > 1 && binding.elementType != OperandType::Str && indices.size() > binding.rank)
        return {};
    return addressOf(binding.geometry ? &*binding.geometry : nullptr, indices);
}

bool VariableStorage::bindingIsLive(const execution::Variable& node, eravar::ScopeId scope) const
{
    const auto* binding = node.binding.data();
    if (!binding || binding->storage != this || binding->revision != m_bindingRevision
        || binding->kind != node.accessKind || binding->identity != node.accessKey) return false;
    // 创建时该键一定未被遮蔽（见 createCellBinding 的守卫），所以世代未变 ⇒ 一定仍干净。
    if (binding->nameGeneration != m_nameGeneration) {
        const bool shadowed =
            (!m_parameters.isEmpty() && m_parameters.contains(binding->key))
            || (!m_references.isEmpty() && m_references.contains(binding->key))
            || (binding->kind == VariableNode::AccessKind::GlobalInt1 && !binding->identity.isPrivate()
                && !m_localAliases.isEmpty() && m_localAliases.contains(binding->key));
        if (shadowed) return false;
        binding->nameGeneration = m_nameGeneration;   // 本世代内不再重查
    }
    if (!node.accessKey.name && !m_privateNames.isEmpty()) {
        const auto names = m_privateNames.constFind(scope);
        if (names != m_privateNames.cend() && names->contains(binding->key)) return false;
    }
    return true;
}

VariableStorage::ResolvedSlot VariableStorage::resolveCell(
    const execution::Variable& node, const QList<int>& indices, eravar::ScopeId scope,
    OperandType type) const
{
    if (bindingIsLive(node, scope)) {
        const auto& binding = *node.binding;
        if (type == binding.elementType) {
            const bool fixedLayout = binding.memberCells || (binding.geometry && binding.geometry->authoritative)
                || binding.geometryRevision == m_geometryRevision;
            const auto offset = fixedLayout && node.fixedOffset && node.fixedIndices && *node.fixedIndices == indices
                ? node.fixedOffset : boundOffset(binding, indices);
            if (auto slot = resolveBoundCell(binding, offset, type)) return std::move(*slot);
        }
        return resolveSlotImpl(binding.key, indices, eravar::kGlobalScope, type, false, &binding);
    }
    if (::VariableAccess::usesKey(node.accessKind) && node.accessKey.name != 0)
        return resolveCell(storageKeyFor(node.accessKey), indices, eravar::kGlobalScope, type);
    return resolveCell(node.name(), indices, scope, type);
}

std::optional<VariableStorage::ResolvedSlot> VariableStorage::resolveBoundCell(
    const execution::CellBinding& binding, std::optional<qint64> offset, OperandType type) const
{
    if (type != binding.elementType || !offset || *offset < 0 || *offset >= kMaxMultiDimElements)
        return {};
    const void* cells = boundCellArray(binding);
    ResolvedSlot slot;
    const auto attach = [cells, offset](auto& span) {
        using T = typename std::decay_t<decltype(span)>::value_type;
        const auto* array = static_cast<const QList<T>*>(cells);
        if (!array || *offset >= array->size()) return false;
        span = {array->constData(), size_t(array->size())};
        return true;
    };
    const bool attached = type == OperandType::Int ? attach(slot.integers)
        : type == OperandType::Float ? attach(slot.floats) : attach(slot.strings);
    if (!attached) return {};
    slot.offset = *offset;
    slot.requestedType = slot.elementType = type;
    slot.access = {binding.kind, binding.resolvedIdentity};
    slot.boundCells = cells;
    return slot;
}

VariableStorage::ResolvedSlot VariableStorage::resolveSlotImpl(
    const QString& name, const QList<int>& indices, eravar::ScopeId scope,
    OperandType type, bool includeShape, const execution::CellBinding* binding) const
{
    ResolvedSlot slot;
    slot.requestedType = type;
    const auto parameterIt = binding || m_parameters.isEmpty() ? m_parameters.constEnd()
        : m_parameters.constFind(eraUpperKey(name));
    const bool hasValueParameter = parameterIt != m_parameters.constEnd();
    if (hasValueParameter) {
        const QVariant& value = parameterIt.value();
        slot.parameterName = name;
        const OperandType parameterType = isStringValue(value) ? OperandType::Str
            : value.typeId() == QMetaType::Double ? OperandType::Float : OperandType::Int;
        // A scalar string argument is a value binding; an indexed reference
        // addresses the declared private array (test_condition_scope). Keep
        // this distinction here so AST and name-based readers share it.
        if (parameterType != OperandType::Str || indices.isEmpty()) {
            slot.access = {VariableNode::AccessKind::Param, {}};
            slot.elementType = parameterType;
            if (type == OperandType::Unknown) slot.requestedType = parameterType;
            if (includeShape) slot.shape = {{1}, 1};
            slot.integer.kind = IntLocusKind::Parameter;
            return slot;
        }
    }
    const QString resolvedKey = binding ? QString() : storageName(name, scope);
    const QString& key = binding ? binding->key : resolvedKey;
    const auto compiled = binding ? m_compiledSlots.constEnd() : m_compiledSlots.constFind(key);
    const bool hasCompiledSlot = compiled != m_compiledSlots.constEnd();
    slot.elementType = binding ? binding->elementType
        : hasCompiledSlot ? compiled->elementType : typeForStorageKey(key);
    // Undeclared dynamic storage has no token type until its first use. Known
    // tokens always report their declaration's type, including REF targets.
    if (slot.elementType == OperandType::Unknown) slot.elementType = type;
    if (type == OperandType::Unknown) type = slot.requestedType = slot.elementType;
    const auto bind = [&slot](const auto& cells) {
        using Cell = typename std::decay_t<decltype(cells)>::value_type;
        if constexpr (std::is_same_v<Cell, qint64>)
            slot.integers = {cells.constData(), size_t(cells.size())};
        else if constexpr (std::is_same_v<Cell, double>)
            slot.floats = {cells.constData(), size_t(cells.size())};
        else
            slot.strings = {cells.constData(), size_t(cells.size())};
    };
    if (slot.elementType == OperandType::Float &&
        (key == QLatin1String("LOCALF") || key == QLatin1String("ARGF"))) {
        const bool local = key == QLatin1String("LOCALF");
        slot.access = {local ? VariableNode::AccessKind::LocalSlot : VariableNode::AccessKind::ArgSlot, {}};
        const auto& cells = local ? m_localFloatVars : m_argFloatVars;
        if (includeShape) slot.shape = {{int(cells.size())}, cells.size()};
        slot.offset = indices.size() <= 1 ? indices.value(0) : -1;
        bind(cells);
        return slot;
    }
    if (type != OperandType::Str && hasValueParameter) {
        // Legacy integer reads with indices can still address a string value parameter.
        slot.access = {VariableNode::AccessKind::Param, {}};
        slot.integer.kind = IntLocusKind::Parameter;
        if (includeShape) slot.shape = shapeOfKey(key);
        slot.offset = indices.value(0);
        return slot;
    }
    slot.access = binding ? VariableAccess{binding->kind, binding->resolvedIdentity}
        : hasCompiledSlot ? compiled->access : accessForStorageKey(key);
    if (includeShape) slot.shape = shapeOfKey(key);
    if (type == OperandType::Str) {
        slot.indices = indices;
        slot.string = resolveStrLocus(key, indices, &slot.access);
        const auto& l = slot.string;
        slot.offset = l.x;
        switch (l.kind) {
        case StrLocusKind::LocalStr:
            bind(m_localStrVars);
            if (includeShape) slot.shape = {{int(m_localStrVars.size())}, m_localStrVars.size()};
            break;
        case StrLocusKind::ArgStr:
            bind(m_argStrVars);
            if (includeShape) slot.shape = {{int(m_argStrVars.size())}, m_argStrVars.size()};
            break;
        case StrLocusKind::GlobalStr: {
            ensureGeometry(l.key);
            const auto geometry = m_geometries.constFind(l.key);
            slot.offset = addressOf(geometry == m_geometries.constEnd() ? nullptr : &geometry.value(), indices);
            const auto cells = m_strSlots.find(l.key);
            if (cells != m_strSlots.end()) bind(cells->second);
            break;
        }
        case StrLocusKind::CharaStr: {
            const auto cells = m_charaStrSlots.constFind(l.key);
            if (cells != m_charaStrSlots.constEnd()) {
                bind(cells.value().cells);
                const auto element = addressOf(&charaGeometry(l.key), l.elements);
                slot.offset = element < 0 ? -1 : cells.value().slotOf(l.charaSlot, element);
            }
            break;
        }
        case StrLocusKind::NegativeIndex:
        case StrLocusKind::WindowTitle:
        case StrLocusKind::SavedataText: break;
        }
    } else {
        slot.integer = resolveIntLocus(name, key, indices, slot.access, binding ? binding->rank : 0);
        const auto& l = slot.integer;
        slot.offset = l.e0;
        switch (l.kind) {
        case IntLocusKind::Local:
            bind(m_localIntVars);
            if (includeShape) slot.shape = {{int(m_localIntVars.size())}, m_localIntVars.size()};
            break;
        case IntLocusKind::Arg:
            bind(m_argIntVars);
            if (includeShape) slot.shape = {{int(m_argIntVars.size())}, m_argIntVars.size()};
            break;
        case IntLocusKind::System:
            if (const auto* cells = systemIntCells(l.key)) bind(*cells);
            break;
        case IntLocusKind::Global1D:
        case IntLocusKind::Global2D:
        case IntLocusKind::Global3D:
        case IntLocusKind::StringSlot: {
            ensureGeometry(l.key);
            const auto geometry = m_geometries.constFind(l.key);
            const int coordinates[] = {l.e0, l.e1, l.e2};
            const size_t rank = l.kind == IntLocusKind::Global3D ? 3
                : (l.kind == IntLocusKind::Global2D ? 2 : 1);
            slot.offset = addressOf(geometry == m_geometries.constEnd() ? nullptr : &geometry.value(),
                                    std::span<const int>(coordinates, rank));
            if (type == OperandType::Float) {
                const auto cells = m_floatSlots.find(l.key);
                if (cells != m_floatSlots.end()) bind(cells->second);
            } else {
                const auto cells = m_intSlots.find(l.key);
                if (cells != m_intSlots.end()) bind(cells->second);
            }
            break;
        }
        case IntLocusKind::CharaInt1D:
        case IntLocusKind::CharaInt2D: {
            const auto cells = m_charaIntSlots.constFind(l.key);
            if (cells != m_charaIntSlots.constEnd()) {
                bind(cells.value().cells);
                const int elements[] = {l.e0, l.e1};
                const size_t rank = l.kind == IntLocusKind::CharaInt2D ? 2 : 1;
                const auto element = addressOf(&charaGeometry(l.key), std::span<const int>(elements, rank));
                slot.offset = element < 0 ? -1 : cells.value().slotOf(l.charaId, element);
            }
            break;
        }
        case IntLocusKind::Parameter:
        case IntLocusKind::CharaStrAsInt: break;
        }
    }
    return slot;
}

QVariant VariableStorage::readValue(const ResolvedSlot& slot) const
{
    // The requested type keeps legacy typed reads from interpreting the other
    // numeric representation. Parameters can choose their bound type at runtime.
    switch (slot.requestedType) {
    case OperandType::Int: return QVariant::fromValue(readInt(slot));
    case OperandType::Float: return QVariant(readFloat(slot));
    case OperandType::Str: return toVariant(readString(slot));
    case OperandType::Unknown:
    case OperandType::Void: return {};
    }
    return {};
}

bool VariableStorage::writeValue(const ResolvedSlot& slot, const QVariant& value)
{
    if (!value.isValid() || slot.requestedType != slot.elementType) return false;
    if (slot.access.kind == VariableNode::AccessKind::Const) return false;
    switch (slot.elementType) {
    case OperandType::Int: {
        if (isStringValue(value)) return false;
        qint64 number;
        if (value.typeId() == QMetaType::Double) {
            const double f = value.toDouble();
            constexpr double limit = 0x1p63;
            if (!(f >= -limit && f < limit)) return false;
            number = static_cast<qint64>(f);
        } else {
            bool ok = false;
            number = value.toLongLong(&ok);
            if (!ok) return false;
        }
        writeInt(slot, number);
        return true;
    }
    case OperandType::Float: {
        if (isStringValue(value)) return false;
        bool ok = false;
        const double number = value.toDouble(&ok);
        return ok && writeFloat(slot, number);
    }
    case OperandType::Str:
        return isStringValue(value) && writeString(slot, flatString(value));
    case OperandType::Unknown:
    case OperandType::Void: return false;
    }
    return false;
}

FlatStringValue VariableStorage::readString(const ResolvedSlot& slot) const
{
    if (slot.requestedType != OperandType::Str || slot.elementType != OperandType::Str) return {};
    if (slot.access.kind == VariableNode::AccessKind::Param)
        return flatString(parameter(slot.parameterName));
    if (slot.offset >= 0 && slot.offset < qint64(slot.strings.size()))
        return slot.strings[size_t(slot.offset)];
    return readStrLocus(slot.string, slot.indices);
}

bool VariableStorage::tryReadFrameString(VariableNode::AccessKind kind, int index,
                                         eravar::ScopeId scope, FlatStringValue& out) const
{
    if (!m_privateTableInstalled || !m_parameters.isEmpty() || !m_references.isEmpty()) return false;
    const bool local = kind == VariableNode::AccessKind::LocalStr;
    const QString name = local ? QStringLiteral("LOCALS") : QStringLiteral("ARGS");
    if (scope != eravar::kGlobalScope) {
        const auto names = m_privateNames.constFind(scope);
        if (names != m_privateNames.cend() && names->contains(name)) return false;
    }
    const auto it = m_compiledSlots.constFind(name);
    if (it == m_compiledSlots.cend() || it->elementType != OperandType::Str || it->access.kind != kind)
        return false;
    out = (local ? m_localStrVars : m_argStrVars).value(index);
    return true;
}

bool VariableStorage::writeString(const ResolvedSlot& slot, const FlatStringValue& value)
{
    if (slot.requestedType != OperandType::Str || slot.elementType != OperandType::Str) return false;
    if (slot.boundCells) {
        auto* cells = const_cast<QList<FlatStringValue>*>(static_cast<const QList<FlatStringValue>*>(slot.boundCells));
        cells->data()[qsizetype(slot.offset)] = value;
        return true;
    }
    if (slot.access.kind == VariableNode::AccessKind::Param) {
        setParameter(slot.parameterName, toVariant(value));
        return true;
    }
    const auto& locus = slot.string;
    // 穷尽所有 kind（无 default）：漏一个 case 在 -Wswitch + -Werror 下编译失败。
    switch (locus.kind) {
    case StrLocusKind::NegativeIndex: return false;
    case StrLocusKind::LocalStr:
        if (locus.x >= kMaxMultiDimElements || slot.indices.size() > 1) return false;
        if (m_localStrVars.size() <= locus.x) m_localStrVars.resize(locus.x + 1);
        m_localStrVars[locus.x] = value;
        return true;
    case StrLocusKind::ArgStr:
        if (locus.x >= kMaxMultiDimElements || slot.indices.size() > 1) return false;
        if (m_argStrVars.size() <= locus.x) m_argStrVars.resize(locus.x + 1);
        m_argStrVars[locus.x] = value;
        return true;
    case StrLocusKind::WindowTitle:
        setWindowTitle(value.text);
        return true;
    case StrLocusKind::SavedataText:
        m_systemStrVars[locus.key] = value;
        return true;
    case StrLocusKind::CharaStr:
        if (locus.charaSlot < 0) return false;
        return writeCharaStrSlot(locus.key, locus.charaSlot, locus.elements, value);
    case StrLocusKind::GlobalStr:
        if (slot.offset >= 0 && slot.offset < qint64(slot.strings.size())
            && slot.offset < kMaxMultiDimElements) {
            m_strSlots[locus.key][qsizetype(slot.offset)] = value;
            return true;
        }
        // One-dimensional cells have no geometry entry. Respect the live
        // declaration/configuration before falling back to lazy allocation.
        if (slot.indices.size() <= 1 && slot.offset >= 0) {
            const auto shape = shapeOfKey(locus.key);
            if (!shape.isEmpty() && slot.offset >= shape.elementCount) return false;
        }
        return writeStrSlot(locus.key, slot.indices, value, "写");
    }
    return false;   // 编译器兜底：switch 已穷尽所有枚举值
}

template<typename T>
const QList<T>* VariableStorage::fixedBoundCells(const execution::Variable& node, eravar::ScopeId scope) const
{
    if (!node.fixedOffset || *node.fixedOffset < 0 || *node.fixedOffset >= kMaxMultiDimElements
        || !bindingIsLive(node, scope)) return nullptr;
    const auto& binding = *node.binding;
    constexpr auto type = std::is_same_v<T, double> ? OperandType::Float
        : (std::is_same_v<T, FlatStringValue> ? OperandType::Str : OperandType::Int);
    if (binding.elementType != type) return nullptr;
    if (!binding.memberCells && !(binding.geometry && binding.geometry->authoritative)
        && binding.geometryRevision != m_geometryRevision) return nullptr;
    const auto* cells = static_cast<const QList<T>*>(boundCellArray(binding));
    return cells && *node.fixedOffset < cells->size() ? cells : nullptr;
}

std::optional<qint64> VariableStorage::tryReadFixedInt(const execution::Variable& node, eravar::ScopeId scope) const
{
    if (const auto* cells = fixedBoundCells<qint64>(node, scope)) return cells->at(*node.fixedOffset);
    return {};
}

std::optional<double> VariableStorage::tryReadFixedFloat(const execution::Variable& node, eravar::ScopeId scope) const
{
    if (const auto* cells = fixedBoundCells<double>(node, scope)) return cells->at(*node.fixedOffset);
    return {};
}

std::optional<FlatStringValue> VariableStorage::tryReadFixedString(const execution::Variable& node,
                                                                  eravar::ScopeId scope) const
{
    if (const auto* cells = fixedBoundCells<FlatStringValue>(node, scope)) return cells->at(*node.fixedOffset);
    return {};
}

bool VariableStorage::tryWriteFixedString(const execution::Variable& node, eravar::ScopeId scope,
                                          const FlatStringValue& value)
{
    const auto* cells = fixedBoundCells<FlatStringValue>(node, scope);
    if (!cells || !node.binding) return false;
    const auto& binding = *node.binding;
    // 多维字符串的取址含几何（越界写会扩边界），交给完整路径；1 维与成员槽
    // （LOCALS / ARGS）只有一个下标，直写单元格。fixedBoundCells 已经保证
    // 偏移落在**活容器**内，容器之外的写在完整路径里按既有口径处理
    // （成员槽扩容 / 声明形状越界拒绝）。
    if (binding.rank > 1) return false;
    if (!binding.memberCells) {
        // 声明形状是 1 维全局串的写权限边界（writeString 的 GlobalStr 分支同口径：
        // **没有**声明形状时只按容器边界，越界写由完整路径懒扩容）。
        if (binding.declaredElements == -1) {
            const auto shape = shapeOfKey(binding.key);
            binding.declaredElements = shape.isEmpty() ? -2 : shape.elementCount;
        }
        if (binding.declaredElements >= 0 && *node.fixedOffset >= binding.declaredElements) return false;
    }
    (*const_cast<QList<FlatStringValue>*>(cells))[*node.fixedOffset] = value;
    return true;
}

bool VariableStorage::tryWriteFixedNumber(const execution::Variable& node, eravar::ScopeId scope,
                                         const QVariant& value)
{
    // Use the live list for copy-on-write. Other conversions use writeValue.
    if (node.valueType() == OperandType::Int && value.typeId() == QMetaType::LongLong) {
        if (const auto* cells = fixedBoundCells<qint64>(node, scope)) {
            (*const_cast<QList<qint64>*>(cells))[*node.fixedOffset] = value.toLongLong();
            return true;
        }
    } else if (node.valueType() == OperandType::Float
        && (value.typeId() == QMetaType::Double || value.typeId() == QMetaType::LongLong)) {
        if (const auto* cells = fixedBoundCells<double>(node, scope)) {
            (*const_cast<QList<double>*>(cells))[*node.fixedOffset] = value.toDouble();
            return true;
        }
    }
    return false;
}

double VariableStorage::readFloat(const ResolvedSlot& slot) const
{
    if (slot.requestedType != OperandType::Float || slot.elementType != OperandType::Float) return 0.0;
    if (slot.access.kind == VariableNode::AccessKind::Param) return parameter(slot.parameterName).toDouble();
    if (slot.offset >= 0 && slot.offset < qint64(slot.floats.size())) return slot.floats[size_t(slot.offset)];
    if (slot.access.kind == VariableNode::AccessKind::LocalSlot || slot.access.kind == VariableNode::AccessKind::ArgSlot)
        throw std::runtime_error("Float frame variable index out of range");
    return 0.0;
}

bool VariableStorage::writeFloat(const ResolvedSlot& slot, double value)
{
    if (slot.requestedType != OperandType::Float || slot.elementType != OperandType::Float) return false;
    if (slot.boundCells) {
        auto* cells = const_cast<QList<double>*>(static_cast<const QList<double>*>(slot.boundCells));
        cells->data()[qsizetype(slot.offset)] = value;
        return true;
    }
    if (slot.access.kind == VariableNode::AccessKind::Param) {
        setParameter(slot.parameterName, value);
        return true;
    }
    if (slot.access.kind == VariableNode::AccessKind::LocalSlot || slot.access.kind == VariableNode::AccessKind::ArgSlot) {
        auto& cells = slot.access.kind == VariableNode::AccessKind::LocalSlot ? m_localFloatVars : m_argFloatVars;
        if (slot.offset < 0 || slot.offset >= cells.size()) return false;
        cells[qsizetype(slot.offset)] = value;
        return true;
    }
    const auto& locus = slot.integer;
    switch (locus.kind) {
    case IntLocusKind::Global1D:
    case IntLocusKind::Global2D:
    case IntLocusKind::Global3D: {
        if (slot.offset < 0 || slot.offset >= kMaxMultiDimElements) return false;
        auto& cells = m_floatSlots[locus.key];
        if (slot.offset >= cells.size()) cells.resize(qsizetype(slot.offset) + 1);
        cells[qsizetype(slot.offset)] = value;
        return true;
    }
    default: return false;
    }
}

double VariableStorage::readFloatByName(const QString& name, const QList<int>& indices, eravar::ScopeId scope) const
{
    return readFloat(resolveCell(name, indices, scope, OperandType::Float));
}

void VariableStorage::writeFloatByName(const QString& name, const QList<int>& indices, double value, eravar::ScopeId scope)
{
    writeFloat(resolveCell(name, indices, scope, OperandType::Float), value);
}

qint64 VariableStorage::readIntByName(const QString& name, const QList<int>& indices,
                                    eravar::ScopeId scope) const
{
    return readInt(resolveCell(name, indices, scope, OperandType::Int));
}

void VariableStorage::writeIntByName(const QString& name, const QList<int>& indices,
                                   qint64 value, eravar::ScopeId scope)
{
    writeInt(resolveCell(name, indices, scope, OperandType::Int), value);
}

qint64 VariableStorage::readInt(const ResolvedSlot& slot) const
{
    if (slot.requestedType != OperandType::Int
        || (slot.elementType != OperandType::Int && slot.integer.kind != IntLocusKind::StringSlot))
        return 0;
    if (slot.offset >= 0 && slot.offset < qint64(slot.integers.size()))
        return slot.integers[size_t(slot.offset)];
    const IntLocus& l = slot.integer;
		// 穷尽所有 kind（无 default）：漏一个 case 在 -Wswitch + -Werror 下编译失败。
		switch (l.kind) {
		case IntLocusKind::Parameter:   return parameter(slot.parameterName).toLongLong();
		case IntLocusKind::CharaInt1D:  return getCharaInt(l.key, l.charaId, l.e0);
		case IntLocusKind::CharaInt2D:  return getCharaInt3D(l.key, l.charaId, l.e0, l.e1);
		case IntLocusKind::CharaStrAsInt: return 0;
		case IntLocusKind::Arg:         return getArgInt(l.e0);
		case IntLocusKind::Local:       return getLocalInt(l.e0);
		case IntLocusKind::StringSlot:  return getGlobalInt1DRaw(l.key, l.e0);
		case IntLocusKind::System:      return readSystemIntKey(l.key, l.e0);
		case IntLocusKind::Global3D:    return getGlobalInt3DRaw(l.key, l.e0, l.e1, l.e2);
		case IntLocusKind::Global2D:    return getGlobalInt2DRaw(l.key, l.e0, l.e1);
		case IntLocusKind::Global1D:    return getGlobalInt1DRaw(l.key, l.e0);
		}
		return 0;   // 编译器兜底：switch 已穷尽所有枚举值
}

void VariableStorage::writeInt(const ResolvedSlot& slot, qint64 value)
{
    if (slot.requestedType != OperandType::Int || slot.elementType != OperandType::Int) return;
    if (slot.boundCells) {
        auto* cells = const_cast<QList<qint64>*>(static_cast<const QList<qint64>*>(slot.boundCells));
        cells->data()[qsizetype(slot.offset)] = value;
        return;
    }
    const IntLocus& l = slot.integer;
    if (slot.offset >= 0 && slot.offset < qint64(slot.integers.size())) {
        QList<qint64>* cells = nullptr;
        switch (l.kind) {
        case IntLocusKind::Global1D:
        case IntLocusKind::Global2D:
        case IntLocusKind::Global3D: cells = &m_intSlots[l.key]; break;
        case IntLocusKind::Local: cells = &m_localIntVars; break;
        case IntLocusKind::Arg: cells = &m_argIntVars; break;
        default: break; // Special tokens retain their setter side effects.
        }
        if (cells) {
            cells->data()[qsizetype(slot.offset)] = value;
            return;
        }
    }
		// 穷尽所有 kind（无 default）：漏一个 case 在 -Wswitch + -Werror 下编译失败。
		switch (l.kind) {
		case IntLocusKind::Parameter:   setParameter(slot.parameterName, value); return;
		case IntLocusKind::CharaInt1D:  setCharaInt(l.key, l.charaId, l.e0, value); return;
		case IntLocusKind::CharaInt2D:  setCharaInt3D(l.key, l.charaId, l.e0, l.e1, value); return;
		case IntLocusKind::CharaStrAsInt: return;   // 字符串：走 assignStringVariable
		case IntLocusKind::Arg:         setArgInt(l.e0, value); return;
		case IntLocusKind::Local:       setLocalInt(l.e0, value); return;
		case IntLocusKind::StringSlot:  return;   // 字符串槽：整型写忽略（不对称）
		// l.key is already the REF target, not a name in the callee's frame.
		case IntLocusKind::System:      writeSystemIntKey(l.key, l.e0, value); return;
		case IntLocusKind::Global3D:    setGlobalInt3DRaw(l.key, l.e0, l.e1, l.e2, value); return;
		case IntLocusKind::Global2D:    setGlobalInt2DRaw(l.key, l.e0, l.e1, value); return;
		case IntLocusKind::Global1D:    setGlobalInt1DRaw(l.key, l.e0, value); return;
		}
}
