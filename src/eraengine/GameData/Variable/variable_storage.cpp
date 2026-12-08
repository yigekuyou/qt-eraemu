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

// 扁平槽容器、取址几何、尺寸与形状。

#include "variable_storage.h"

#include "ast/model/expression_ast.h"
#include "ast/tables/system_variables.h"
#include "Config/config_loader.h"
#include "eraengine_log.h"
#include "variable_storage_detail.h"

#include <QCoreApplication>
#include <QDebug>
#include <QSet>

#include <algorithm>
#include <limits>
#include <stdexcept>

using eravar::detail::checkedShapeProduct;
using eravar::detail::checkedShapeStrides;
using eravar::detail::isPlainSystemStringArray;

VariableStorage::VariableStorage(QObject *parent)
		: QObject(parent)
{
		initializeFloatFrame();
		// Initialize system variable containers
		m_day.fill(0, 1000);
		m_money.fill(0, 1000);
		m_time.fill(0, 1000);
		m_item.fill(0, 1000);
		m_itemsales.fill(0, 1000);
		m_noitem.fill(0, 1000);
		m_bought.fill(0, 1000);
		m_pband.fill(0, 1000);
		m_flag.fill(0, 10000);
		m_tflag.fill(0, 1000);
		m_target.fill(0, 1000);
		m_master.fill(0, 1000);
		m_player.fill(0, 1000);
		m_assi.fill(0, 1000);
		m_assiplay.fill(0, 1000);
		m_up.fill(0, 1000);
		m_down.fill(0, 1000);
		m_losebase.fill(0, 1000);
		m_palamlv.fill(0, 1000);
		m_explv.fill(0, 1000);
		restoreReplaceDefaults();
		m_ejac.fill(0, 1000);
		m_prevcom.fill(0, 1000);
		m_selectcom.fill(0, 1000);
		m_nextcom.fill(0, 1000);
		m_result.fill(0, 1500);
		m_count.fill(0, 1000);
		m_a.fill(0, 1000);
		m_b.fill(0, 1000);
		m_c.fill(0, 1000);

		// 变量尺寸表在 EraEngine::loadConstantData() 中从 CSV 目录读入
		// （对齐 C#：读取 <CsvDir>/VariableSize.CSV）

		// Register system variable types
		for (int i = 0; i < SYSTEM_VARIABLES.size(); ++i) {
				const auto &entry = SYSTEM_VARIABLES.at(i);
				m_variableTypes[entry.name] = entry.info;
				m_variableIdentifiers[entry.name] = VariableIdentifier(entry.name, entry.info);
		}

		// 内建角色数据变量：`CFLAG:角色:下标` 必须落到角色存储，否则所有元素
		// 会挤在同一槽位而互相覆盖（表现为「变量似乎不可变」）。
		// 数值角色变量 —— 标量（元素维 0）与一维数组（元素维 1）。
		// 对照 C# VariableCode：__CHARACTER_DATA__ 且非 __ARRAY_2D__。
		for (const char *name : {"ISASSI", "NO"}) {
				registerCharaDataVariable(QString::fromLatin1(name), false, 0);
		}
		for (const char *name : {"BASE", "MAXBASE", "ABL", "TALENT", "EXP", "MARK", "PALAM",
		                         "SOURCE", "EX", "CFLAG", "JUEL", "RELATION", "EQUIP", "TEQUIP",
		                         "STAIN", "GOTJUEL", "NOWEX", "DOWNBASE", "CUP", "CDOWN", "TCVAR"}) {
				registerCharaDataVariable(QString::fromLatin1(name), false, 1);
		}
		// 二维角色数组 CDFLAG:角色:x:y
		registerCharaDataVariable(QStringLiteral("CDFLAG"), false, 2);
		// 内建角色字符串变量：标量（NAME/CALLNAME/…）+ 数组（CSTR）
		for (const char *name : {"NAME", "CALLNAME", "NICKNAME", "MASTERNAME"}) {
				registerCharaDataVariable(QString::fromLatin1(name), true, 0);
		}
		registerCharaDataVariable(QStringLiteral("CSTR"), true, 1);
}

// ---------------------------------------------------------------------------
// 扁平槽位序列（唯一的容器形态）
//
// 每个存储键 = 一条扁平 QList；维数不决定容器，只决定取址几何：
//     offset = Σ idx[d] · strides[d]        （addressOf，唯一的取址公式）
// CHARADATA 的每个角色另有一块：
//     slot   = baseOf(charaSlot) + offset   （CharaArena::slotOf，唯一的角色公式）
// baseOf 是一张**显式基址表**（角色号 -> arena 起址）：出现的角色号 = 已分配，
// 未出现的 = 未分配（读 0 / 空串，读路径不分配）。arena 只给写过的角色号追加块
// （块长 = elementCount），所以槽位总数 = 写过的角色数 × elementCount，
// 而不是 maxCharaSlot × elementCount。
// 形状仍只由 shapeOf 回答；容器里的几何缓存（m_geometries / m_charaGeometries）
// 只有 installGeometry 一个写入点。权威几何（authoritative）就是声明/CSV 的同一份
// 事实；非权威几何是**取址边界**（越界写长出来的 extents + 每次取址都要的 strides），
// 它不回答形状 —— shapeOf 读不到它（见 shapeOfKey）。
// ---------------------------------------------------------------------------

void VariableStorage::installGeometry(QHash<QString, SlotGeometry>& map,
                                      const QString& storageKey,
                                      const QList<int>& lengths, const QList<int>& strides,
                                      qint64 elementCount, bool allocated, bool authoritative)
{
    if (storageKey.isEmpty()) return;
    SlotGeometry geometry;
    geometry.lengths = lengths;
    geometry.elementCount = elementCount > 0 ? elementCount
        : (authoritative && !lengths.isEmpty() ? 0 : 1);   // 标量也占一格；无效声明保持不可寻址
    geometry.allocated = allocated;
    geometry.authoritative = authoritative;
    if (strides.size() == lengths.size()) {
        geometry.strides = strides;
    } else {
        // 兜底：调用方没给 strides 时按「最后一维连续」补一次。
        geometry.strides.resize(lengths.size());
        if (!checkedShapeStrides(lengths, geometry.strides)) return;
    }
    map.insert(storageKey, geometry);
}

qint64 VariableStorage::addressOf(const SlotGeometry* geometry, std::span<const int> indices)
{
    if (geometry == nullptr) {
        // 无几何：只有 1D 语义（扁平序号），容器按需增长。多维坐标无法取址。
        if (indices.size() >= 2) return -1;
        return indices.empty() ? 0 : qint64(indices.front());
    }
    if (indices.empty()) return geometry->elementCount > 0 ? 0 : -1;
    if (indices.size() == 1) {
        // 扁平写法：X[flat]（与 X:i:j:k 共用同一条序列）。
        const qint64 flat = indices.front();
        return (flat >= 0 && flat < geometry->elementCount) ? flat : -1;
    }
    const size_t rank = size_t(geometry->lengths.size());
    if (indices.size() > rank) return -1;                 // 下标个数超过维数
    qint64 offset = 0;
    for (size_t d = 0; d < indices.size(); ++d) {
        const int index = indices[d];
        if (index < 0 || index >= geometry->lengths.at(d)) return -1;
        offset += qint64(index) * geometry->strides.at(d);   // 唯一的取址公式
    }
    if (offset < 0 || offset >= geometry->elementCount) return -1;
    return offset;
}

// 唯一的角色块取址公式在 CharaArena::slotOf（头文件）：基址表 + 元素偏移。
// 未分配的角色号（基址表缺键）-> -1：读 0 / 空串；写路径先 ensureBlock。

// 外接几何（运行期才长出来的数组）扩容：把边界扩到包含 indices，并按新 strides
// 把既有数据重排（行主序逐格搬）。权威几何（声明/CSV）不走这里 —— 越界写忽略。
template <typename SlotList>
static void restrideInto(SlotList& cells, const QList<int>& fromLengths,
                         const QList<int>& toLengths, const QList<int>& toStrides,
                         qint64 fromCount, qint64 toCount)
{
    if (fromLengths.isEmpty() || fromLengths == toLengths || fromCount <= 0) return;
    if (cells.isEmpty()) return;
    SlotList moved(static_cast<qsizetype>(toCount));
    // 旧行主序逐格 -> 新偏移（最后一维连续，与取址公式同一口径）。
    const bool twoAxis = fromLengths.size() == 2;
    for (qint64 i = 0; i < fromCount && i < cells.size(); ++i) {
        qint64 dst = 0;
        if (fromLengths.size() <= 1) {
            dst = i;
        } else if (twoAxis) {
            const int d0 = fromLengths.at(0), d1 = fromLengths.at(1);
            const int x = int((i / d1) % d0), y = int(i % d1);
            dst = qint64(x) * toStrides.at(0) + qint64(y) * toStrides.at(1);
        } else {
            const int d1 = fromLengths.at(1), d2 = fromLengths.at(2);
            const int z = int(i % d2); const qint64 t = i / d2;
            const int y = int(t % d1), x = int(t / d1);
            dst = qint64(x) * toStrides.at(0) + qint64(y) * toStrides.at(1)
                  + qint64(z) * toStrides.at(2);
        }
        if (dst >= 0 && dst < toCount) moved[qsizetype(dst)] = cells.at(qsizetype(i));
    }
    cells = moved;
}

// 几何变化后既有数据的搬家：两种容器形态各一份实现（按容器类型重载）。
//   · 扁平序列（全局/私有）：整条重排；
//   · 角色 arena：逐块重排 —— 每块都是「该角色自己的元素序列」，
//     块长随 elementCount 变，基址按原角色块的**追加顺序**（基址升序）重算。
template <typename Cell>
void VariableStorage::restrideSlots(QList<Cell>& cells, const SlotGeometry& before,
                                    const SlotGeometry& after)
{
    restrideInto(cells, before.lengths, after.lengths, after.strides,
                 before.elementCount, after.elementCount);
}

template <typename Cell>
void VariableStorage::restrideSlots(CharaArena<Cell>& arena, const SlotGeometry& before,
                                    const SlotGeometry& after)
{
    if (arena.bases.isEmpty()) return;
    QList<QPair<qint64, int>> order;   // (块基址, 角色号)：基址升序 = 追加顺序
    order.reserve(arena.bases.size());
    for (auto it = arena.bases.constBegin(); it != arena.bases.constEnd(); ++it)
        order.append({it.value(), it.key()});
    std::sort(order.begin(), order.end());
    CharaArena<Cell> moved;
    moved.cells.reserve(qsizetype(order.size()) * qsizetype(after.elementCount));
    for (const auto& entry : order) {
        QList<Cell> block = arena.cells.mid(qsizetype(entry.first),
                                           qsizetype(before.elementCount));
        restrideInto(block, before.lengths, after.lengths, after.strides,
                     before.elementCount, after.elementCount);
        if (block.size() < after.elementCount) block.resize(qsizetype(after.elementCount));
        const qint64 base = moved.cells.size();
        moved.cells.append(block);
        moved.bases.insert(entry.second, base);
    }
    arena = moved;
}

// 无几何（或运行期外接几何）的多维写：装/扩几何，返回新几何下的取址。
// 返回 -2 = 不能装（负下标），-1 = 无法取址（权威几何越界 / 下标个数不足）。
template <typename SlotList>
qint64 VariableStorage::extendExtents(QHash<QString, SlotGeometry>& map,
                                      const QString& storageKey, const QList<int>& indices,
                                      SlotList& cells)
{
    if (indices.size() < 2) return -1;
    for (int index : indices) if (index < 0) return -2;
    QList<int> lengths;
    for (int index : indices) {
        if (index == std::numeric_limits<int>::max()) return -1;
        lengths.append(index + 1);
    }
    const auto it = map.constFind(storageKey);
    const bool known = it != map.constEnd();
    if (known && it.value().authoritative) return -1;   // 权威几何：越界写忽略
    SlotGeometry before;                                 // known 时的旧几何快照
    if (known) before = it.value();
    if (known) {
        bool grew = false;
        for (int d = 0; d < lengths.size(); ++d) {
            const int was = it.value().lengths.value(d);
            if (was > lengths[d]) lengths[d] = was;     // 既有边界不缩
            if (lengths[d] != was || d >= it.value().lengths.size()) grew = true;
        }
        if (!grew) return addressOf(&it.value(), indices);
    }
    // 元素总数必须在**合并完既有边界之后**算：边界只扩不缩（count 是几何事实）。
    qint64 count = 1;
    for (int n : lengths) {
        if (n <= 0 || count > kMaxMultiDimElements / n) return -1;
        count *= n;
    }
    QList<int> strides(lengths.size(), 1);
    qint64 acc = 1;
    for (int d = lengths.size() - 1; d >= 0; --d) {
        if (acc > std::numeric_limits<int>::max()) return -1;
        strides[d] = int(acc);
        acc *= lengths.at(d);
    }
    installGeometry(map, storageKey, lengths, strides, count, /*allocated=*/false,
                    /*authoritative=*/false);
    const SlotGeometry& after = *map.constFind(storageKey);
    if (known) restrideSlots(cells, before, after);
    return addressOf(&after, indices);
}

// ---- 唯一的写规则（读同理）：取址 -> 按需把容器长到 offset+1 -> 写 ----
bool VariableStorage::writeIntSlot(const QString& storageKey, const QList<int>& indices,
                                   qint64 value, const char* operation)
{
    ensureGeometry(storageKey);
    const auto it = m_geometries.constFind(storageKey);
    qint64 offset = it == m_geometries.constEnd() ? addressOf(nullptr, indices)
                                                  : addressOf(&it.value(), indices);
    if (offset < 0) {
        // 只有「没有几何」或「运行期外接几何」才允许扩边界；权威几何（声明/CSV）
        // 越界写忽略 —— 与旧实现「声明多维不长」同口径。
        if (indices.size() >= 2
            && (it == m_geometries.constEnd() || !it.value().authoritative)) {
            ++m_geometryRevision;
            offset = extendExtents(m_geometries, storageKey, indices, m_intSlots[storageKey]);
        } else {
            qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 变量") << storageKey << operation
                                 << QCoreApplication::translate("LoadWarnings", "越界（忽略）: indices=") << indices;
        }
    }
    if (offset < 0 || offset >= kMaxMultiDimElements) {
        if (offset >= kMaxMultiDimElements)
            qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 变量") << storageKey << operation
                                 << QCoreApplication::translate("LoadWarnings", "下标超过上限") << kMaxMultiDimElements << QCoreApplication::translate("LoadWarnings", "，拒绝分配");
        return false;
    }
    auto& cells = m_intSlots[storageKey];
    if (offset >= cells.size()) cells.resize(qsizetype(offset) + 1);  // 唯一的懒扩容
    cells[qsizetype(offset)] = value;
    return true;
}

bool VariableStorage::writeStrSlot(const QString& storageKey, const QList<int>& indices,
                                   const FlatStringValue& value, const char* operation)
{
    ensureGeometry(storageKey);
    const auto it = m_geometries.constFind(storageKey);
    qint64 offset = it == m_geometries.constEnd() ? addressOf(nullptr, indices)
                                                  : addressOf(&it.value(), indices);
    if (offset < 0) {
        // 只有「没有几何」或「运行期外接几何」才允许扩边界；权威几何（声明/CSV）
        // 越界写忽略 —— 与旧实现「声明多维不长」同口径。
        if (indices.size() >= 2
            && (it == m_geometries.constEnd() || !it.value().authoritative)) {
            ++m_geometryRevision;
            offset = extendExtents(m_geometries, storageKey, indices, m_strSlots[storageKey]);
        } else {
            qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 变量") << storageKey << operation
                                 << QCoreApplication::translate("LoadWarnings", "越界（忽略）: indices=") << indices;
        }
    }
    if (offset < 0 || offset >= kMaxMultiDimElements) {
        if (offset >= kMaxMultiDimElements)
            qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 变量") << storageKey << operation
                                 << QCoreApplication::translate("LoadWarnings", "下标超过上限") << kMaxMultiDimElements << QCoreApplication::translate("LoadWarnings", "，拒绝分配");
        return false;
    }
    auto& cells = m_strSlots[storageKey];
    if (offset >= cells.size()) cells.resize(qsizetype(offset) + 1);
    cells[qsizetype(offset)] = value;
    return true;
}

qint64 VariableStorage::readIntSlot(const QString& storageKey, const QList<int>& indices) const
{
    ensureGeometry(storageKey);
    const auto geometry = m_geometries.constFind(storageKey);
    const qint64 offset = geometry == m_geometries.constEnd()
        ? addressOf(nullptr, indices) : addressOf(&geometry.value(), indices);
    if (offset < 0) return 0;
    const auto it = m_intSlots.find(storageKey);
    if (it == m_intSlots.end() || offset >= it->second.size()) return 0;
    return it->second.at(qsizetype(offset));
}

FlatStringValue VariableStorage::readStrSlot(const QString& storageKey,
                                             const QList<int>& indices) const
{
    ensureGeometry(storageKey);
    const auto geometry = m_geometries.constFind(storageKey);
    const qint64 offset = geometry == m_geometries.constEnd()
        ? addressOf(nullptr, indices) : addressOf(&geometry.value(), indices);
    if (offset < 0) return {};
    const auto it = m_strSlots.find(storageKey);
    if (it == m_strSlots.end() || offset >= it->second.size()) return {};
    return it->second.at(qsizetype(offset));
}

// ---- CHARADATA：碎片化角色号 -> 连续 arena + 显式基址表 ----
// 每变量一块 arena；块长 = 该变量每角色的元素数（几何 elementCount）。
// 几何来自 shapeOf（声明 -> VariableSize.csv），首次访问时经 installGeometry 登记。
void VariableStorage::ensureCharaGeometry(const QString& storageKey)
{
    if (m_charaGeometries.contains(storageKey)) return;
    const ArrayShape shape = declaredShapeOfKey(storageKey);
    qint64 count = 1;
    QList<int> lengths = shape.lengths;
    QList<int> strides(lengths.size(), 1);
    if (!lengths.isEmpty()) {
        if (!checkedShapeProduct(lengths, count)
            || (shape.elementCount > 0 && shape.elementCount != count)
            || !checkedShapeStrides(lengths, strides)) {
            installGeometry(m_charaGeometries, storageKey, lengths,
                            QList<int>(lengths.size(), 0), 0,
                            /*allocated=*/false, /*authoritative=*/true);
            return;
        }
    }
    installGeometry(m_charaGeometries, storageKey, lengths, strides, count,
                    /*allocated=*/false, /*authoritative=*/!lengths.isEmpty());
}

const SlotGeometry& VariableStorage::charaGeometry(const QString& storageKey) const
{
    static const SlotGeometry kScalar{};
    const auto it = m_charaGeometries.constFind(storageKey);
    return it == m_charaGeometries.constEnd() ? kScalar : it.value();
}

// CHARADATA 写路径的唯一规则：取块（未分配则在该变量自己的 arena 尾部追加一块）->
// 基址 + 元素偏移。读路径不经过这里（读纯性：未分配就是 0 / 空串）。
// 上限：块长 = 每角色元素数，与多维声明同一阈值 kMaxMultiDimElements；超限拒绝分配
// （诊断与多维声明同形），容器与基址表都不变 —— 与「越界写忽略」同口径。
template <typename Cell>
qint64 VariableStorage::charaWriteSlot(QHash<QString, CharaArena<Cell>>& map,
                                       const QString& storageKey, int charaSlot,
                                       qint64 elementOffset, const QList<int>& elements)
{
    const SlotGeometry& geometry = charaGeometry(storageKey);
    const qint64 elementCount = geometry.elementCount;
    if (elementCount <= 0 || elementCount > kMaxMultiDimElements) {
        qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 角色变量") << storageKey << QCoreApplication::translate("LoadWarnings", "元素数") << elementCount
                             << QCoreApplication::translate("LoadWarnings", "超过上限") << kMaxMultiDimElements << QCoreApplication::translate("LoadWarnings", "，拒绝分配");
        return -1;
    }
    CharaArena<Cell>& arena = map[storageKey];
    if (arena.ensureBlock(charaSlot, elementCount) < 0) {
        qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 角色变量") << storageKey
                             << QCoreApplication::translate("LoadWarnings", "越界（忽略）: chara=") << charaSlot << QCoreApplication::translate("LoadWarnings", "元素=") << elements;
        return -1;
    }
    return arena.slotOf(charaSlot, elementOffset);
}

template <typename Cell>
void VariableStorage::zeroCharaSlots(QHash<QString, CharaArena<Cell>>& map, const QString& key)
{
	auto it = map.find(key);
	if (it == map.end()) return;
	it.value().cells.fill(Cell{});
}

// 模板定义留在本文件（容器形态的实现细节），调用点在 variable_storage_chara.cpp：
// 只有「整型角色槽」一种形态，显式实例化把符号交给链接器。
template void VariableStorage::zeroCharaSlots<qint64>(QHash<QString, CharaArena<qint64>>& map,
                                                      const QString& key);

qint64 VariableStorage::readCharaIntSlot(const QString& storageKey, int charaSlot,
                                         const QList<int>& elements) const
{
    const SlotGeometry& geometry = charaGeometry(storageKey);
    const qint64 offset = addressOf(&geometry, elements);
    if (offset < 0) return 0;
    // 读是**纯**的：只查基址表，未分配的角色号直接 0，绝不在这里开块。
    const auto it = m_charaIntSlots.constFind(storageKey);
    if (it == m_charaIntSlots.constEnd()) return 0;
    const qint64 slot = it.value().slotOf(charaSlot, offset);
    if (slot < 0 || slot >= it.value().cells.size()) return 0;
    return it.value().cells.at(qsizetype(slot));
}

FlatStringValue VariableStorage::readCharaStrSlot(const QString& storageKey, int charaSlot,
                                                  const QList<int>& elements) const
{
    const SlotGeometry& geometry = charaGeometry(storageKey);
    const qint64 offset = addressOf(&geometry, elements);
    if (offset < 0) return {};
    const auto it = m_charaStrSlots.constFind(storageKey);
    if (it == m_charaStrSlots.constEnd()) return {};
    const qint64 slot = it.value().slotOf(charaSlot, offset);
    if (slot < 0 || slot >= it.value().cells.size()) return {};
    return it.value().cells.at(qsizetype(slot));
}

void VariableStorage::writeCharaIntSlot(const QString& storageKey, int charaSlot,
                                        const QList<int>& elements, qint64 value)
{
    ensureCharaGeometry(storageKey);
    qint64 offset = addressOf(&charaGeometry(storageKey), elements);
    if (offset < 0) {
        const auto invalid = m_charaGeometries.constFind(storageKey);
        if (invalid != m_charaGeometries.constEnd() && invalid.value().authoritative
            && invalid.value().elementCount <= 0) {
            qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 角色变量") << storageKey << QCoreApplication::translate("LoadWarnings", "元素数")
                                 << invalid.value().elementCount << QCoreApplication::translate("LoadWarnings", "超过上限")
                                 << kMaxMultiDimElements << QCoreApplication::translate("LoadWarnings", "，拒绝分配");
            return;
        }
        // 无几何/运行期外接几何才扩边界（每角色 stride 随 elementCount 一起变）。
        const auto it = m_charaGeometries.constFind(storageKey);
        if (elements.size() >= 2 && (it == m_charaGeometries.constEnd() || !it.value().authoritative))
            offset = extendExtents(m_charaGeometries, storageKey, elements, m_charaIntSlots[storageKey]);
        if (offset < 0) {
            qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 角色变量") << storageKey
                                 << QCoreApplication::translate("LoadWarnings", "越界（忽略）: chara=") << charaSlot << QCoreApplication::translate("LoadWarnings", "元素=") << elements;
            return;
        }
    }
    // 扩边界会重装几何（map.insert 可能使引用失效）：几何取扩后的事实。
    // 写路径唯一的分配点：未分配的角色号追加一块（块长 = elementCount）。
    const qint64 slot = charaWriteSlot(m_charaIntSlots, storageKey, charaSlot, offset, elements);
    if (slot < 0) return;
    m_charaIntSlots[storageKey].cells[qsizetype(slot)] = value;
    if (m_charaList.isEmpty() && !m_charaTemplatesReady
        && storageKey == QLatin1String("RELATION"))
        m_csvRelationIndices[charaSlot].insert(int(offset));
}

bool VariableStorage::writeCharaStrSlot(const QString& storageKey, int charaSlot,
                                        const QList<int>& elements, const FlatStringValue& value)
{
    ensureCharaGeometry(storageKey);
    qint64 offset = addressOf(&charaGeometry(storageKey), elements);
    if (offset < 0) {
        const auto invalid = m_charaGeometries.constFind(storageKey);
        if (invalid != m_charaGeometries.constEnd() && invalid.value().authoritative
            && invalid.value().elementCount <= 0) {
            qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 角色变量") << storageKey << QCoreApplication::translate("LoadWarnings", "元素数")
                                 << invalid.value().elementCount << QCoreApplication::translate("LoadWarnings", "超过上限")
                                 << kMaxMultiDimElements << QCoreApplication::translate("LoadWarnings", "，拒绝分配");
            return false;
        }
        // 无几何/运行期外接几何才扩边界（每角色 stride 随 elementCount 一起变）。
        const auto it = m_charaGeometries.constFind(storageKey);
        if (elements.size() >= 2 && (it == m_charaGeometries.constEnd() || !it.value().authoritative))
            offset = extendExtents(m_charaGeometries, storageKey, elements, m_charaStrSlots[storageKey]);
        if (offset < 0) {
            qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 角色变量") << storageKey
                                 << QCoreApplication::translate("LoadWarnings", "越界（忽略）: chara=") << charaSlot << QCoreApplication::translate("LoadWarnings", "元素=") << elements;
            return false;
        }
    }
    // 扩边界会重装几何（map.insert 可能使引用失效）：几何取扩后的事实。
    const qint64 slot = charaWriteSlot(m_charaStrSlots, storageKey, charaSlot, offset, elements);
    if (slot < 0) return false;
    m_charaStrSlots[storageKey].cells[qsizetype(slot)] = value;
    return true;
}

// 几何缺失时从形状的唯一入口登记（声明 -> VariableSize.csv）。维数 1 不登记：
// 1D 的取址就是扁平序号，没有几何可言（见 addressOf(nullptr, ...)）。
void VariableStorage::ensureGeometry(const QString& storageKey) const
{
    if (m_geometries.contains(storageKey)) return;
    const ArrayShape shape = declaredShapeOfKey(storageKey);
    if (shape.dimension() < 2) return;
    ++m_geometryRevision;
    if (shape.elementCount <= 0) {
        installGeometry(m_geometries, storageKey, shape.lengths,
                        QList<int>(shape.lengths.size(), 0), 0,
                        /*allocated=*/false, /*authoritative=*/true);
        return;
    }
    QList<int> strides;
    qint64 count = 0;
    if (!checkedShapeProduct(shape.lengths, count)
        || shape.elementCount != count
        || !checkedShapeStrides(shape.lengths, strides)) {
        installGeometry(m_geometries, storageKey, shape.lengths,
                        QList<int>(shape.lengths.size(), 0), 0,
                        /*allocated=*/false, /*authoritative=*/true);
        return;
    }
    installGeometry(m_geometries, storageKey, shape.lengths, strides, count,
                    /*allocated=*/false, /*authoritative=*/true);
}

void VariableStorage::installMultiDimArray(const QString& storageKey, const QList<int>& lengths,
                                           const QList<int>& strides, bool stringArray,
                                           bool allocate, bool floatArray)
{
    if (storageKey.isEmpty() || lengths.size() < 2) return;
    qint64 count = 1;
    for (int n : lengths) {
        if (n <= 0) return;                  // 维数未定稿：不注册
        if (count > std::numeric_limits<qint64>::max() / n) { count = -1; break; }
        count *= n;
    }
    if (count <= 0) return;
    const auto existing = m_geometries.constFind(storageKey);
    if (existing != m_geometries.constEnd()) {
        // 同键同形状：幂等（装载 pass 与按需分配都可能调用）。
        if (existing.value().lengths == lengths) return;
        qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 多维变量") << storageKey << QCoreApplication::translate("LoadWarnings", "形状冲突，保留首次声明");
        return;
    }
    ++m_geometryRevision;
    if (count > kMaxMultiDimElements) {
        // 不分配，但保留声明形状：越界判定/VARSIZE 仍与声明一致。
        qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 多维变量") << storageKey << QCoreApplication::translate("LoadWarnings", "元素数") << count
                             << QCoreApplication::translate("LoadWarnings", "超过上限") << kMaxMultiDimElements << QCoreApplication::translate("LoadWarnings", "，拒绝分配");
        installGeometry(m_geometries, storageKey, lengths,
                        QList<int>(lengths.size(), 0), 0,
                        /*allocated=*/false, /*authoritative=*/true);
        return;
    }
    installGeometry(m_geometries, storageKey, lengths, strides, count,
                    /*allocated=*/allocate, /*authoritative=*/true);
    if (!allocate) return;   // 只登记几何（CHARADATA：元素在角色容器里）
    if (stringArray)
        m_strSlots.insert_or_assign(storageKey, QList<FlatStringValue>(qsizetype(count), FlatStringValue{}));
    else if (floatArray)
        m_floatSlots.insert_or_assign(storageKey, QList<double>(qsizetype(count), 0.0));
    else
        m_intSlots.insert_or_assign(storageKey, QList<qint64>(qsizetype(count), 0));
}

qint64 VariableStorage::multiDimAllocatedElements() const
{
    qint64 n = 0;
    for (auto it = m_geometries.constBegin(); it != m_geometries.constEnd(); ++it) {
        if (!it.value().allocated) continue;
        n += it.value().elementCount;
    }
    return n;
}

qint64 VariableStorage::multiDimAllocatedBytes() const
{
    qint64 bytes = 0;
    for (auto it = m_geometries.constBegin(); it != m_geometries.constEnd(); ++it) {
        if (!it.value().allocated) continue;
        const bool isStr = m_strSlots.contains(it.key());
        bytes += it.value().elementCount * qint64(isStr ? sizeof(FlatStringValue) : sizeof(qint64));
    }
    return bytes;
}

void VariableStorage::clearForReload()
{
    // Full script/game teardown, not C# ResetData/ResetGlobalData. A newly
    // constructed C# VariableData owns fresh instance dictionaries (:19-21).
    // Discard all objects here, including unlisted ones, before replacing config.
    m_forkMaps.reset();
    m_forkDocuments.reset();
    m_forkTables.reset();
    VariableStorage defaults;
    std::swap(m_intSlots, defaults.m_intSlots);
    std::swap(m_floatSlots, defaults.m_floatSlots);
    std::swap(m_strSlots, defaults.m_strSlots);
    std::swap(m_charaIntSlots, defaults.m_charaIntSlots);
    std::swap(m_charaStrSlots, defaults.m_charaStrSlots);
    std::swap(m_csvIntSlots, defaults.m_csvIntSlots);
    std::swap(m_csvStrSlots, defaults.m_csvStrSlots);
    std::swap(m_geometries, defaults.m_geometries);
    std::swap(m_charaGeometries, defaults.m_charaGeometries);
    std::swap(m_systemIntVars, defaults.m_systemIntVars);
    std::swap(m_systemStrVars, defaults.m_systemStrVars);
    std::swap(m_parameters, defaults.m_parameters);
    std::swap(m_privateNames, defaults.m_privateNames);
    std::swap(m_compiledSlots, defaults.m_compiledSlots);
    ++m_bindingRevision;
    std::swap(m_references, defaults.m_references);
    std::swap(m_localIntVars, defaults.m_localIntVars);
    std::swap(m_argIntVars, defaults.m_argIntVars);
    std::swap(m_localStrVars, defaults.m_localStrVars);
    std::swap(m_argStrVars, defaults.m_argStrVars);
    std::swap(m_localFloatVars, defaults.m_localFloatVars);
    std::swap(m_argFloatVars, defaults.m_argFloatVars);
    ++m_floatResetGeneration;
    std::swap(m_localAliases, defaults.m_localAliases);
    std::swap(m_day, defaults.m_day);
    std::swap(m_money, defaults.m_money);
    std::swap(m_time, defaults.m_time);
    std::swap(m_item, defaults.m_item);
    std::swap(m_itemsales, defaults.m_itemsales);
    std::swap(m_noitem, defaults.m_noitem);
    std::swap(m_bought, defaults.m_bought);
    std::swap(m_pband, defaults.m_pband);
    std::swap(m_flag, defaults.m_flag);
    std::swap(m_tflag, defaults.m_tflag);
    std::swap(m_target, defaults.m_target);
    std::swap(m_master, defaults.m_master);
    std::swap(m_player, defaults.m_player);
    std::swap(m_assi, defaults.m_assi);
    std::swap(m_assiplay, defaults.m_assiplay);
    std::swap(m_up, defaults.m_up);
    std::swap(m_down, defaults.m_down);
    std::swap(m_losebase, defaults.m_losebase);
    std::swap(m_palamlv, defaults.m_palamlv);
    std::swap(m_explv, defaults.m_explv);
    std::swap(m_ejac, defaults.m_ejac);
    std::swap(m_prevcom, defaults.m_prevcom);
    std::swap(m_selectcom, defaults.m_selectcom);
    std::swap(m_nextcom, defaults.m_nextcom);
    std::swap(m_result, defaults.m_result);
    std::swap(m_count, defaults.m_count);
    std::swap(m_a, defaults.m_a);
    std::swap(m_b, defaults.m_b);
    std::swap(m_c, defaults.m_c);
    std::swap(m_charaDataVars, defaults.m_charaDataVars);
    std::swap(m_charaList, defaults.m_charaList);
    std::swap(m_charaSp, defaults.m_charaSp);
    std::swap(m_existCsv, defaults.m_existCsv);
    std::swap(m_charaTemplatesReady, defaults.m_charaTemplatesReady);
    std::swap(m_replaceDefaults, defaults.m_replaceDefaults);
    std::swap(m_csvRelationIndices, defaults.m_csvRelationIndices);
    std::swap(m_variableTypes, defaults.m_variableTypes);
    std::swap(m_variableIdentifiers, defaults.m_variableIdentifiers);
    std::swap(m_variableConfig, defaults.m_variableConfig);
    // 名表随 m_privateNames 一起作废（重载后由装载收尾重新安装）。
    m_privateTableInstalled = false;
    setWindowTitle(defaults.m_windowTitle);
}

// VariableSize.csv 的唯一入口：文本已由 CsvTextTable 读过（常量名表也要读
// VariableSize.csv —— 它的第 0 列同时是一张名表）。这里只解析 + 应用尺寸。
// （对齐 C# GameData/Variable/VariableData.cs 的 processSystemVariableSize）
bool VariableStorage::loadVariableSizesFromText(const QString& text, const QString& label)
{
		if (!m_variableConfig.loadFromText(text)) {
				qWarning() << QCoreApplication::translate("LoadWarnings", "[var] VariableSize 加载失败:") << label;
				return false;
		}
		applyVariableSizes();
		initializeFloatFrame();
		qDebug() << "[var] VariableSize 加载:" << label;
		return true;
}

void VariableStorage::loadReplaceDefaults(const ConfigLoader& config)
{
    // IntList values use '/' in C# ConfigItem<List<Int64>>. Parse as Int64,
    // never through ConfigLoader::getInt/configInt (which narrow to int).
    ReplaceDefaults defaults;
    const auto readList = [&config](const QString& key, QList<qint64>& target) {
        const QString text = config.configText(key);
        if (text.trimmed().isEmpty()) return;
        QList<qint64> values;
        for (const QString& part : text.split(QLatin1Char('/'))) {
            bool ok = false;
            const qint64 value = part.trimmed().toLongLong(&ok);
            if (!ok) return;
            values.append(value);
        }
        target = std::move(values);
    };
    const auto readInteger = [&config](const QString& key, qint64& target) {
        bool ok = false;
        const qint64 value = config.configText(key).trimmed().toLongLong(&ok);
        if (ok) target = value;
    };
    readList(QStringLiteral("汚れの初期値"), defaults.stain);
    readList(QStringLiteral("EXPLVの初期値"), defaults.explv);
    readList(QStringLiteral("PALAMLVの初期値"), defaults.palamlv);
    readInteger(QStringLiteral("PBANDの初期値"), defaults.pband);
    readInteger(QStringLiteral("RELATIONの初期値"), defaults.relation);
    m_replaceDefaults = std::move(defaults);
    restoreReplaceDefaults();
}

void VariableStorage::restoreReplaceDefaults()
{
    // VariableData.SetDefaultValue: bounded copy, zero-fill the remainder.
    const auto restore = [](QList<qint64>& target, const QList<qint64>& defaults) {
        target.fill(0);
        const qsizetype count = qMin(target.size(), defaults.size());
        for (qsizetype i = 0; i < count; ++i) target[i] = defaults.at(i);
    };
    restore(m_palamlv, m_replaceDefaults.palamlv);
    restore(m_explv, m_replaceDefaults.explv);
    m_pband.fill(0);
    if (!m_pband.isEmpty()) m_pband[0] = m_replaceDefaults.pband;
}

// 尺寸表 -> 容器：只处理有独立容器的系统变量
void VariableStorage::applyVariableSizes()
{
        ++m_geometryRevision;
		const auto resize1D = [this](const QString& name, QList<qint64>& vec) {
				const int n = m_variableConfig.getSize1D(name);
				if (n > 0 && n <= kMaxMultiDimElements) vec.resize(n);
				else if (n > kMaxMultiDimElements)
					qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 变量") << name << QCoreApplication::translate("LoadWarnings", "元素数") << n
					                     << QCoreApplication::translate("LoadWarnings", "超过上限") << kMaxMultiDimElements << QCoreApplication::translate("LoadWarnings", "，拒绝分配");
		};
		resize1D(QStringLiteral("DAY"), m_day);
		resize1D(QStringLiteral("MONEY"), m_money);
		resize1D(QStringLiteral("TIME"), m_time);
		resize1D(QStringLiteral("ITEM"), m_item);
		resize1D(QStringLiteral("ITEMSALES"), m_itemsales);
		resize1D(QStringLiteral("ITEMPRICE"), m_itemprice);
		resize1D(QStringLiteral("NOITEM"), m_noitem);
		resize1D(QStringLiteral("BOUGHT"), m_bought);
		resize1D(QStringLiteral("PBAND"), m_pband);
		resize1D(QStringLiteral("FLAG"), m_flag);
		resize1D(QStringLiteral("TFLAG"), m_tflag);
		resize1D(QStringLiteral("TARGET"), m_target);
		resize1D(QStringLiteral("MASTER"), m_master);
		resize1D(QStringLiteral("PLAYER"), m_player);
		resize1D(QStringLiteral("ASSI"), m_assi);
		resize1D(QStringLiteral("ASSIPLAY"), m_assiplay);
		resize1D(QStringLiteral("UP"), m_up);
		resize1D(QStringLiteral("DOWN"), m_down);
		resize1D(QStringLiteral("LOSEBASE"), m_losebase);
		resize1D(QStringLiteral("PALAMLV"), m_palamlv);
		resize1D(QStringLiteral("EXPLV"), m_explv);
		resize1D(QStringLiteral("EJAC"), m_ejac);
		resize1D(QStringLiteral("PREVCOM"), m_prevcom);
		resize1D(QStringLiteral("SELECTCOM"), m_selectcom);
		resize1D(QStringLiteral("NEXTCOM"), m_nextcom);
		resize1D(QStringLiteral("RESULT"), m_result);
		resize1D(QStringLiteral("COUNT"), m_count);
		resize1D(QStringLiteral("A"), m_a);
		resize1D(QStringLiteral("B"), m_b);
		resize1D(QStringLiteral("C"), m_c);
}

bool VariableStorage::isDeclaredVariable(const QString& name, eravar::ScopeId scope) const
{
        // C# IdentifierDictionary.cs:484-537 resolves private and global tokens;
        // user CHARADATA is a token too, stored separately in our declaration table.
        // Do not infer identity from cells, geometry, or VariableConfig.
        // REF identity is the resolved target token, never merely the formal.
        QString targetScope = eravar::nameOf(scope);
        QString targetName = name;
        const QString upper = eraUpperKey(name);
        if (const auto ref = m_references.constFind(upper); ref != m_references.cend())
            eravar::splitPrivateStorageKey(ref->key, targetScope, targetName);
        return (m_saveVariableTable
                && (m_saveVariableTable->find(targetName, targetScope)
                    || m_saveVariableTable->findCharaData(targetName)))
            || (sysvar::systemVariableTypeDyn(targetName.toStdString()) != OperandType::Unknown
                && (!sysvar::containsName(sysvar::kFrameFloatNames, targetName.toStdString())
                    || m_variableConfig.getSize1D(eraUpperKey(targetName)) > 0));
}

VariableStorage::ArrayShape VariableStorage::shapeOf(const QString& name,
                                                    eravar::ScopeId scope) const
{
        if (m_saveVariableTable && !m_saveVariableTable->dimensionsResolved() && !hasReference(name)) {
                // VARSIZE in a dimension expression runs before the runtime name and
                // slot tables are installed. Look up the live declaration in its scope.
                const QString& owner = eravar::nameOf(scope);
                const auto* decl = m_saveVariableTable->find(name, owner);
                if (decl && decl->scope == VarScope::Local)
                        return declaredShapeOfKey(eravar::makePrivateStorageKey(decl->scopeKey, decl->name));
                return declaredShapeOfKey(eraUpperKey(name));
        }
        return shapeOfKey(storageName(name, scope));
}

VariableStorage::ArrayShape VariableStorage::declaredShapeOfKey(const QString& storageKey) const
{
        // 1) 声明（形状的所有者）。复合键 "段身份\x1fNAME" 拆回 (名字, 段身份文本)；
        //    裸键 = 广域声明。键已在 storageName 里做过 REF 别名解析，所以
        //    `#DIM REF` 形参问到的是**目标**数组的声明形状（对齐 C# ReferenceToken）。
        //    声明查不到时再按名字试 CHARADATA（角色数据是名字级身份，见
        //    VariableTable::findCharaData）。
        if (m_saveVariableTable) {
                // 「可用形状」= lengths 非空且至少一维 > 0。全 0 的是占位/未定稿
                //（`#DIMS REF X, 0, 0`、DYNAMIC），不算形状 —— 继续往下回落。
                const auto usable = [](const VariableDecl* d) {
                        if (d == nullptr || d->lengths.isEmpty()) return false;
                        for (int n : d->lengths)
                                if (n > 0) return true;
                        return false;
                };
                QString declScope;
                QString declName;
                eravar::splitPrivateStorageKey(storageKey, declScope, declName);
                const VariableDecl* d = m_saveVariableTable->find(declName, declScope);
                if (!usable(d)) d = m_saveVariableTable->findCharaData(declName);
                if (usable(d)) {
                        ArrayShape shape;
                        shape.lengths = d->lengths;
                        shape.elementCount = d->elementCount;
                        if (shape.elementCount <= 0) {
                                qint64 count = 0;
                                if (!checkedShapeProduct(shape.lengths, count)) {
                                        shape.elementCount = 0;
                                        return shape;
                                }
                                shape.elementCount = count;
                        } else {
                                qint64 count = 0;
                                if (!checkedShapeProduct(shape.lengths, count)
                                    || shape.elementCount != count) {
                                        shape.elementCount = 0;
                                        return shape;
                                }
                        }
                        return shape;
                }
        }
        // 2) 装载期尺寸表（系统变量 / CSV 名表 / 扩展变量）。这是**装载期**来源，
        //    不是「容器现在多大」。
        QString scratch;
        const QString& upper = eraUpperKey(storageKey, scratch);
        const auto product = [](const QList<int>& lengths) {
                qint64 count = 0;
                checkedShapeProduct(lengths, count);
                return count;
        };
        const QVector<int> sizes3 = m_variableConfig.getSize3D(upper);
        if (!sizes3.isEmpty()) {
                ArrayShape shape;
                for (int n : sizes3) shape.lengths.append(n);
                shape.elementCount = product(shape.lengths);
                return shape;
        }
        const QPair<int, int> sizes2 = m_variableConfig.getSize2D(upper);
        if (sizes2.first > 0 || sizes2.second > 0) {
                ArrayShape shape;
                shape.lengths = QList<int>{sizes2.first, sizes2.second};
                shape.elementCount = product(shape.lengths);
                return shape;
        }
        const int size1 = m_variableConfig.getSize1D(upper);
        if (size1 > 0) {
                ArrayShape shape;
                shape.lengths = QList<int>{size1};
                shape.elementCount = size1;
                return shape;
        }
        return {};
}

VariableStorage::ArrayShape VariableStorage::shapeOfKey(const QString& storageKey) const
{
        if (storageKey == QLatin1String("LOCALF"))
            return {{int(m_localFloatVars.size())}, m_localFloatVars.size()};
        if (storageKey == QLatin1String("ARGF"))
            return {{int(m_argFloatVars.size())}, m_argFloatVars.size()};
        if (const auto it = m_compiledSlots.constFind(storageKey); it != m_compiledSlots.constEnd())
            return it->shape;
        // 形状**只**来自装载期事实：声明 -> VariableConfig（唯一一份回落顺序在
        // declaredShapeOfKey）。运行期外接几何（extendExtents 长出来的边界）只服务
        // 取址（addressOf 需要 strides），**不进形状**：
        //   · 它依赖执行历史（有没有人先写过），拿它当形状会让同一变量的 VARSIZE
        //     在「先读」与「先写再读」两种顺序下给两个答案；
        //   · 它与 allocatedSlots 同属容器事实，2D/3D 也没有特殊理由升格为形状
        //     （1D 早就按同一条原则处理：任意前缀都有意义，槽位数不是形状）。
        // 越界写的边界扩展仍然存在（extendExtents），只是不再回答「变量有多大」。
        return declaredShapeOfKey(storageKey);
}

int VariableStorage::arraySize(const QString& name, eravar::ScopeId scope) const
{
        // C# LocalVariableToken.GetLength(), VariableToken.cs:555-563: frame size.
        const QString key = storageName(name, scope);
        if (key == QLatin1String("LOCAL")) return m_localIntVars.size();
        if (key == QLatin1String("LOCALS")) return m_localStrVars.size();
        if (key == QLatin1String("ARG")) return m_argIntVars.size();
        if (key == QLatin1String("ARGS")) return m_argStrVars.size();
        const ArrayShape shape = shapeOfKey(key);
        // Internal callers may probe missing shapes; allocatedSlots is diagnostic only.
        return shape.lengthOf(0);
}

std::optional<int> VariableStorage::fixedSystemIntSize(const QString& uppercaseName) const
{
    if (const auto* cells = systemIntCells(uppercaseName)) return int(cells->size());
    return std::nullopt;
}

int VariableStorage::allocatedSlots(const QString& key) const
{
        // 容器当前已分配的槽位数（**不是形状**：装载期形状见 shapeOf）。
        // 旧名 arraySizeRaw 会被误当成形状读者（VARSIZE 曾回落到这里），故改名。
        // 几何可在首读时登记而尚未分配；多维也只统计实际扁平容器。

		// 局部/实参槽不在 m_global* 容器里，单独报尺寸
		if (key == QLatin1String("ITEMPRICE")) return m_itemprice.size();   // 常量容器（不在 m_global* 里）
		if (key == QLatin1String("LOCAL")) return m_localIntVars.size();
		if (key == QLatin1String("LOCALS")) return m_localStrVars.size();
		if (key == QLatin1String("ARG")) return m_argIntVars.size();
		if (key == QLatin1String("ARGS")) return m_argStrVars.size();
		if (key == QLatin1String("LOCALF")) return m_localFloatVars.size();
		if (key == QLatin1String("ARGF")) return m_argFloatVars.size();
		if (auto it = m_strSlots.find(key); it != m_strSlots.end()) return int(it->second.size());
		if (auto it = m_intSlots.find(key); it != m_intSlots.end()) return int(it->second.size());
		// CHARADATA：容器事实 = arena 里**已分配**的槽位数（写过的角色块之和），
		// 不是「最大角色号 × 每角色元素数」。
		if (auto it = m_charaIntSlots.constFind(key); it != m_charaIntSlots.constEnd())
			return int(it->cells.size());
		if (auto it = m_charaStrSlots.constFind(key); it != m_charaStrSlots.constEnd())
			return int(it->cells.size());
		return 0;
}

QList<int> VariableStorage::arrayLengthsInCurrentFrame(const QString& name) const
{
    return arrayLengths(name, m_privateScopeId);   // 当前帧（旧语义）
}

QList<int> VariableStorage::arrayLengths(const QString& name, eravar::ScopeId scope) const
{
    // Same token validation as C# VarsizeMethod, Creator.Method.cs:2372-2375.
    if (!isDeclaredVariable(name, scope))
        throw std::runtime_error(QCoreApplication::translate("LoadWarnings", "数组长度查询：\"%1\"不是变量名")
                                     .arg(name).toStdString());
    const QString key = storageName(name, scope);
    if (key == QLatin1String("LOCAL") || key == QLatin1String("LOCALS")
        || key == QLatin1String("ARG") || key == QLatin1String("ARGS"))
        return {arraySize(name, scope)};
    return shapeOfKey(key).lengths;
}

void VariableStorage::ensureArraySize(const QString& name, int size, bool stringArray,
                                      eravar::ScopeId scope)
{
		if (size <= 0 || size > kMaxMultiDimElements) {
            if (size > kMaxMultiDimElements)
                qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 变量") << name << QCoreApplication::translate("LoadWarnings", "元素数") << size
                                     << QCoreApplication::translate("LoadWarnings", "超过上限") << kMaxMultiDimElements << QCoreApplication::translate("LoadWarnings", "，拒绝分配");
            return;
        }
		// 多维变量的容量由声明决定，不允许「第一次写时偷偷扩容」。
		const QString key = storageName(name, scope);
		if (isMultiDimArray(key)) return;
		// 唯一的懒扩容：把扁平序列长到 size（只增不减）。
		if (stringArray) {
			auto& values = m_strSlots[key];
			if (values.size() < size) values.resize(size);
		} else {
			auto& values = m_intSlots[key];
			if (values.size() < size) values.resize(size);
		}
}

// Initializers are in flat row-major order for every element type.
void VariableStorage::applyDeclaredDefault(const QString& storageKey, OperandType type, int ensureSize,
                                           const QList<qint64>& integers, const QList<double>& floats,
                                           const QStringList& strings)
{
    const auto apply = [ensureSize](auto& cells, const auto& defaults) {
        using Cell = typename std::decay_t<decltype(cells)>::value_type;
        const qsizetype count = qMax(qsizetype(ensureSize), defaults.size());
        if (cells.size() < count) cells.resize(count);
        for (qsizetype i = 0; i < defaults.size(); ++i) cells[i] = Cell(defaults.at(i));
    };
    if (type == OperandType::Str) apply(m_strSlots[storageKey], strings);
    else if (type == OperandType::Float) apply(m_floatSlots[storageKey], floats);
    else if (type == OperandType::Int) apply(m_intSlots[storageKey], integers);
}

void VariableStorage::initialize(int maxCharacters, int localSize)
{
		Q_UNUSED(maxCharacters)
		qDebug() << "[var] initialize localSize =" << localSize;
		// 脚本（重）装载后私有作用域的名字表可能变化 —— 整张作用域表作废。
		// 复位「已安装」标记：下一次装载收尾（EraParseTable::finalizeBindings ->
		// installPrivateScopeTable）会重新装；在那之前 setPrivateScope 退回按
		// 调用方名字建表（旧行为），不会出现「已安装但空表」的静默退化。
		m_privateNames.clear();
        m_compiledSlots.clear();
        ++m_bindingRevision;
		m_privateTableInstalled = false;
		m_privateScopeId = eravar::kGlobalScope;
		if (localSize > 0) {
				m_localIntVars.fill(0, localSize);
				m_localStrVars.fill(FlatStringValue{}, localSize);
		}
}

// ================= 全局整型 3D 实现示例 =================

VariableStorage::VariableAccess VariableStorage::resolveVariableAccess(
    const QString& name, const VariableDecl* declaration, bool parameter,
    bool characterData, bool readOnly)
{
    using Kind = VariableNode::AccessKind;
    const QString upper = eraUpperKey(name);
    const auto* d = declaration;
    const bool functionLocal = d && d->scope == VarScope::Local && !d->scopeKey.isEmpty();
    const auto declaredAccess = [&]() -> VariableAccess {
        const eravar::VariableKey key{
            .scope = functionLocal ? eravar::internName(d->scopeKey) : eravar::kGlobalScope,
            .name = eravar::internName(upper)};
        if (d->isReference) return {Kind::Param, {}};
        if (d->isConst) return {Kind::Const, key};
        const int dim = qMax(1, d->dimension);
        const Kind kind = d->type == OperandType::Str
            ? (dim >= 3 ? Kind::GlobalStr3 : dim == 2 ? Kind::GlobalStr2 : Kind::GlobalStr1)
            : (dim >= 3 ? Kind::GlobalInt3 : dim == 2 ? Kind::GlobalInt2 : Kind::GlobalInt1);
        return {kind, key};
    };
    // IdentifierDictionary.GetVariableToken:483-537. A private token wins
    // independently of whether its spelling also has a system save identity.
    if (parameter) return {Kind::Param, {}};
    if (functionLocal)
        return d->isCharaData ? VariableAccess{Kind::Chara, {}} : declaredAccess();
    const auto slot = tokenizeSlot(upper);
    if (slot.keyword == SlotKeyword::Local)
        return {slot.type == OperandType::Str ? Kind::LocalStr : Kind::LocalSlot, {}};
    if (slot.keyword == SlotKeyword::Arg)
        return {slot.type == OperandType::Str ? Kind::ArgStr : Kind::ArgSlot, {}};
    static const QSet<QString> pseudo = {
        "RAND", "RANDDATA", "LINECOUNT", "EMUERA_VERSION", "__INT_MAX__", "__INT_MIN__",
        "GAMEBASE", "RESULTS", "SAVEDATA_TEXT", "WINDOW_TITLE", "LASTLOAD_NO", "LASTLOAD_VERSION", "LASTLOAD_TEXT"
    };
    if (upper.startsWith(QLatin1String("GAMEBASE_")) || pseudo.contains(upper))
        return {Kind::Pseudo, {}};
    if ((d && d->isCharaData) || characterData) return {Kind::Chara, {}};
    if (sysvar::systemStorageNames().contains(upper)) return {Kind::System, {}};
    if (d) return declaredAccess();
    if (readOnly) return {Kind::Const, {}};
    // 纯字符串系统数组（GLOBALS / STR / TSTR / SAVESTR）：存储就是 m_strSlots 上
    // 的一条扁平序列，没有第二套通道（对照 MONEYLABEL / DRAWLINESTR 走 provider，
    // DAY / MONEY 之类数值名走 IntLocusKind::System），也没有声明可改写取址。
    // 因此可以和「未声明的全局数组」一样在装载期定键：运行期按绑定直取，
    // 不必每次进 Dynamic 链做按名解析 —— 这正是全局串读写的开销来源。
    // （多维写法 GLOBALS:0:5 由 evaluateVariable 的维数守卫退回 Dynamic。）
    if (isPlainSystemStringArray(upper))
        return {Kind::GlobalStr1, {.scope = eravar::kGlobalScope, .name = eravar::internName(upper)}};
    if (sysvar::systemVariableMetadataDyn(upper.toStdString()).type != OperandType::Unknown)
        return {};
    return {Kind::GlobalInt1, {.scope = eravar::kGlobalScope, .name = eravar::internName(upper)}};
}
