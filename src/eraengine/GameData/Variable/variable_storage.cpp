#include "ast/print_template.h"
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
#include "variable_storage.h"
#include "ast/word.h"
#include "Config/config_loader.h"
#include "extension_save_adapter.h"
#include <cstring>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <QSet>
#include <QDebug>
#include "eraengine_log.h"
#include "expression_evaluator.h"
#include "expression_ir.h"
#include "ast/system_variables.h"
#include "ast/name_interner.h"
#include "extension_save_adapter.h"
#include <QCoreApplication>

namespace {

// 「存储只有一条扁平串序列」的系统字符串数组名（大写）。见 resolveVariableAccess。
bool isPlainSystemStringArray(const QString& upper) {
    static const QSet<QString> names = {
        QStringLiteral("GLOBALS"), QStringLiteral("STR"),
        QStringLiteral("TSTR"), QStringLiteral("SAVESTR")
    };
    return names.contains(upper);
}

bool checkedShapeProduct(const QList<int>& lengths, qint64& product)
{
    product = 1;
    for (const int length : lengths) {
        if (length <= 0 || product > erasave::kMaxVariableElements / length)
            return false;
        product *= length;
    }
    return true;
}

bool checkedShapeStrides(const QList<int>& lengths, QList<int>& strides)
{
    strides.fill(1, lengths.size());
    qint64 acc = 1;
    for (int d = lengths.size() - 1; d >= 0; --d) {
        const int length = lengths.at(d);
        if (length <= 0) return false;
        if (acc > std::numeric_limits<int>::max()) return false;
        strides[d] = int(acc);
        if (acc > erasave::kMaxVariableElements / length) return false;
        acc *= length;
    }
    return true;
}

} // namespace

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

QList<int> VariableStorage::multiDimLengths(const QString& storageKey) const
{
    const auto it = m_geometries.constFind(storageKey);
    return it == m_geometries.constEnd() ? QList<int>() : it.value().lengths;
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

int VariableStorage::arraySizeInCurrentFrame(const QString& name) const
{
        return arraySize(name, m_privateScopeId);   // 当前帧（旧语义）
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

void VariableStorage::ensureArraySizeInCurrentFrame(const QString& name, int size, bool stringArray)
{
		ensureArraySize(name, size, stringArray, m_privateScopeId);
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
void VariableStorage::setGlobalInt3DInCurrentFrame(const QString &name, int x, int y, int z, qint64 val)
{
		setGlobalInt3DRaw(storageNameInCurrentFrame(name), x, y, z, val);
}

qint64 VariableStorage::getGlobalInt3DInCurrentFrame(const QString &name, int x, int y, int z) const
{
		return getGlobalInt3DRaw(storageNameInCurrentFrame(name), x, y, z);
}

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

// ================= 角色整型变量 =================
// 扁平 + 角色 stride：槽位 = 角色号·elementCount + 元素偏移。Raw：按**运行时
// 下标**直接存取（不做 运行时->模板 翻译），供角色列表自身使用。
void VariableStorage::setCharaIntRaw(const QString &name, int charaId, int index, qint64 value)
{
		if (charaId < 0 || index < 0) return;
		// CSV loading historically addressed raw character blocks by CSV number.
		// Once a runtime list exists, keep that compatibility only for an address
		// outside the instance range; normal in-range raw access remains instance-based.
		if (charaId >= m_charaList.size()) {
			const int instance = m_charaList.indexOf(charaId);
			if (instance >= 0) charaId = instance;
		}
		writeCharaIntSlot(storageName(name, eravar::kGlobalScope), charaId, {index}, value);
}

void VariableStorage::setCharaInt(const QString &name, int charaId, int index, qint64 value)
{
		if (charaId < 0 || index < 0) return;
		setCharaIntRaw(name, charaId, index, value);
}

// ---------------------------------------------------------------------------
// 训练流程变量重置（对齐 C# GameData/Variable/VariableEvaluator.cs
//   UpdateAfterShowUsercom / UpdateAfterInputCom）
// ---------------------------------------------------------------------------
void VariableStorage::updateAfterShowUsercom()
{
		// UP = 0, DOWN = 0, LOSEBASE = 0（全局 1D）
		m_up.fill(0);
		m_down.fill(0);
		m_losebase.fill(0);
		// 各角色 DOWNBASE = 0, CUP = 0, CDOWN = 0
		static const char* const kCharaKeys[] = {"DOWNBASE", "CUP", "CDOWN"};
		for (const char* k : kCharaKeys)
				zeroCharaSlots(m_charaIntSlots, storageName(QString::fromLatin1(k), eravar::kGlobalScope));
}

void VariableStorage::updateAfterInputCom()
{
		// 各角色 NOWEX = 0（对齐 C#：选择中以外的角色也全部重置）
		zeroCharaSlots(m_charaIntSlots, storageName(QStringLiteral("NOWEX"), eravar::kGlobalScope));
}

void VariableStorage::updateAfterSourceCheck()
{
        zeroCharaSlots(m_charaIntSlots, storageName(QStringLiteral("SOURCE"), eravar::kGlobalScope));
}

void VariableStorage::updateInBeginTrain()
{
		// 对齐 C# GameData/Variable/VariableEvaluator.cs UpdateInBeginTrain()：
		// BEGIN TRAIN 的入口（@EVENTTRAIN 之前）把「上一轮调教」遗留的变量复位。
		//
		// 关键：NEXTCOM = -1。系统层 endCallEventTrain() 见到 NEXTCOM >= 0 就会
		// 「不显示行动菜单、直接执行 NEXTCOM 指定的调教指令」（C# 的
		// CALLTRAIN/連続実行 机制；C# 同一处还会把 NEXTCOM 写回 0，靠 ERB 自己
		// 改值避免死循环 —— 参 Process.SystemProc.cs endCallEventTrain）。
		// 本移植此前完全没有接这个复位，容器初值又是 0，于是执行到
		// BEGIN TRAIN 时 NEXTCOM == 0 >= 0 恒成立 —— 起床后必然「跳」进
		// COM0（eraTW 的 [0] 愛撫），行动菜单被整段跳过。
		setAssiplay(0, 0);
		setPrevcom(0, -1);
		setNextcom(0, -1);

		// TFLAG 全部 0、TSTR 全部 ""（C# 同处逐一 fill）
		m_tflag.fill(0);
		const int tstrSize = m_variableConfig.getSize1D(QStringLiteral("TSTR"));
		for (int i = 0; i < tstrSize; ++i) {
				setGlobalStr1D(QStringLiteral("TSTR"), i, QString(), eravar::kGlobalScope);
		}

		// 全角色数值归零（C#：GOTJUEL/TEQUIP/EX/STAIN/PALAM/SOURCE/TCVAR）。
		static const char* const kCharaKeys[] = {
			"GOTJUEL", "TEQUIP", "EX", "PALAM", "SOURCE", "TCVAR", "STAIN",
		};
		for (const char* k : kCharaKeys)
				zeroCharaSlots(m_charaIntSlots, storageName(QString::fromLatin1(k), eravar::kGlobalScope));
        // The same defaults are used by RESET_STAIN and BEGIN TRAIN.
        for (int character = 0; character < charaNum(); ++character)
            resetStain(character);
}

void VariableStorage::resetStain(int character)
{
    // VariableEvaluator.setDefaultStain truncates and zero-fills independently
    // of the initial CharacterData constructor (whose STAIN is all zero).
    const int size = m_variableConfig.getSize1D(QStringLiteral("STAIN"));
    if (size <= 0 || size > kMaxMultiDimElements) return;
    for (int i = 0; i < size; ++i)
        setCharaInt(QStringLiteral("STAIN"), character, i, m_replaceDefaults.stain.value(i));
}

qint64 VariableStorage::getCharaInt(const QString &name, int charaId, int index) const
{
		if (charaId < 0 || index < 0) return 0;
		return readCharaIntSlot(storageName(name, eravar::kGlobalScope), charaId, {index});
}

// ================= 角色字符串变量 =================
void VariableStorage::setCharaStr(const QString &name, int charaId, int index, const QString &value)
{
		if (charaId < 0 || index < 0) return;
		setCharaStrRaw(name, charaId, index, value);
}

void VariableStorage::setCharaStrRaw(const QString &name, int charaId, int index, const QString &value)
{
		if (charaId < 0 || index < 0) return;
		if (charaId >= m_charaList.size()) {
			const int instance = m_charaList.indexOf(charaId);
			if (instance >= 0) charaId = instance;
		}
		writeCharaStrSlot(storageName(name, eravar::kGlobalScope), charaId, {index}, FlatStringValue(value));
}

QString VariableStorage::getCharaStr(const QString &name, int charaId, int index) const
{
		if (charaId < 0 || index < 0) return QString();
		return readCharaStrSlot(storageName(name, eravar::kGlobalScope), charaId, {index}).text;
}

// ================= 角色列表（ADDCHARA / DELCHARA / CHARANUM）=================
// 对齐 C# VariableEvaluator.AddChara / DelChara：ADDCHARA 把 CSV 模板登记为
// C# 为每次 ADDCHARA 构造新的 CharacterData；CSV 号只是该实例的初始模板。
template <typename Cell>
void VariableStorage::seedCharaInstance(QHash<QString, CharaArena<Cell>>& runtime,
                                        const QHash<QString, CharaArena<Cell>>& csv,
                                        int instance, int csvNo)
{
    for (auto it = csv.constBegin(); it != csv.constEnd(); ++it) {
        const auto source = it.value().bases.constFind(csvNo);
        if (source == it.value().bases.constEnd()) continue;
        const auto geometry = charaGeometry(it.key());
        if (geometry.elementCount <= 0) continue;
        auto& target = runtime[it.key()];
        const qint64 base = target.ensureBlock(instance, geometry.elementCount);
        if (base < 0) continue;
        for (qint64 i = 0; i < geometry.elementCount; ++i)
            target.cells[qsizetype(base + i)] = it.value().cells.value(qsizetype(source.value() + i));
    }
}

template <typename Cell>
void VariableStorage::eraseCharaInstance(QHash<QString, CharaArena<Cell>>& runtime, int instance)
{
    for (auto it = runtime.begin(); it != runtime.end(); ++it) it.value().bases.remove(instance);
}

template <typename Cell>
void VariableStorage::copyCharaInstance(QHash<QString, CharaArena<Cell>>& runtime, int dst, int src)
{
    for (auto it = runtime.begin(); it != runtime.end(); ++it) {
        const auto source = it.value().bases.constFind(src);
        if (source == it.value().bases.constEnd()) { it.value().bases.remove(dst); continue; }
        const auto geometry = charaGeometry(it.key());
        const qint64 base = it.value().ensureBlock(dst, geometry.elementCount);
        if (base < 0) continue;
        for (qint64 i = 0; i < geometry.elementCount; ++i)
            it.value().cells[qsizetype(base + i)] = it.value().cells.value(qsizetype(source.value() + i));
    }
}

template <typename Cell>
void VariableStorage::swapCharaInstances(QHash<QString, CharaArena<Cell>>& runtime, int a, int b)
{
    for (auto it = runtime.begin(); it != runtime.end(); ++it) {
        auto& arena = it.value();
        const auto ia = arena.bases.constFind(a), ib = arena.bases.constFind(b);
        const bool hasA = ia != arena.bases.constEnd(), hasB = ib != arena.bases.constEnd();
        if (hasA && hasB) {
            const auto geometry = charaGeometry(it.key());
            for (qint64 i = 0; i < geometry.elementCount; ++i)
                std::swap(arena.cells[qsizetype(ia.value() + i)], arena.cells[qsizetype(ib.value() + i)]);
        }
        if (hasA != hasB) {
            const qint64 base = hasA ? ia.value() : ib.value();
            arena.bases.remove(hasA ? a : b);
            arena.bases.insert(hasA ? b : a, base);
        }
    }
}

template <typename Cell>
QHash<QString, VariableStorage::CharaArena<Cell>> VariableStorage::makeCsvSnapshot(
    const QHash<QString, CharaArena<Cell>>& runtime) const
{
    QHash<QString, CharaArena<Cell>> result;
    for (auto it = runtime.constBegin(); it != runtime.constEnd(); ++it) {
        const auto geometry = charaGeometry(it.key());
        auto& target = result[it.key()];
        for (auto baseIt = it.value().bases.constBegin(); baseIt != it.value().bases.constEnd(); ++baseIt) {
            const qint64 base = target.ensureBlock(baseIt.key(), geometry.elementCount);
            if (base < 0) continue;
            for (qint64 i = 0; i < geometry.elementCount; ++i)
                target.cells[qsizetype(base + i)] = it.value().cells.value(qsizetype(baseIt.value() + i));
        }
    }
    return result;
}

template <typename Cell>
void VariableStorage::remapCharaInstances(QHash<QString, CharaArena<Cell>>& runtime,
                                           const QList<int>& oldForNew)
{
    for (auto it = runtime.begin(); it != runtime.end(); ++it) {
        CharaArena<Cell> moved;
        const auto geometry = charaGeometry(it.key());
        for (int newIndex = 0; newIndex < oldForNew.size(); ++newIndex) {
            const auto source = it.value().bases.constFind(oldForNew.at(newIndex));
            if (source == it.value().bases.constEnd()) continue;
            const qint64 base = moved.ensureBlock(newIndex, geometry.elementCount);
            if (base < 0) continue;
            for (qint64 i = 0; i < geometry.elementCount; ++i)
                moved.cells[qsizetype(base + i)] = it.value().cells.value(qsizetype(source.value() + i));
        }
        it.value() = std::move(moved);
    }
}

void VariableStorage::seedCharaInstance(int instance, int csvNo)
{
    seedCharaInstance(m_charaIntSlots, m_csvIntSlots, instance, csvNo);
    seedCharaInstance(m_charaStrSlots, m_csvStrSlots, instance, csvNo);
    seedRelation(instance, csvNo, m_csvIntSlots);
}

void VariableStorage::seedRelation(int instance, int csvNo,
                                  const QHash<QString, CharaArena<qint64>>& templates)
{
    // CharacterData(constant, tmpl, varData): fill RELATION first, then
    // overwrite only dictionary entries. Copying a zero-filled template block
    // alone loses the distinction between an omitted field and explicit zero.
    const QString key = QStringLiteral("RELATION");
    ensureCharaGeometry(key);
    const qint64 count = charaGeometry(key).elementCount;
    if (count <= 0 || count > kMaxMultiDimElements) return;
    auto& target = m_charaIntSlots[key];
    const qint64 base = target.ensureBlock(instance, count);
    if (base < 0) return;
    std::fill_n(target.cells.begin() + qsizetype(base), qsizetype(count), m_replaceDefaults.relation);
    const auto source = templates.constFind(key);
    const auto indices = m_csvRelationIndices.constFind(csvNo);
    if (source == templates.constEnd() || indices == m_csvRelationIndices.constEnd()) return;
    for (const int index : indices.value()) {
        if (index < 0 || index >= count) continue;
        const qint64 slot = source.value().slotOf(csvNo, index);
        if (slot >= 0 && slot < source.value().cells.size())
            target.cells[qsizetype(base + index)] = source.value().cells.at(qsizetype(slot));
    }
}

void VariableStorage::eraseCharaInstance(int instance)
{
    eraseCharaInstance(m_charaIntSlots, instance);
    eraseCharaInstance(m_charaStrSlots, instance);
}
void VariableStorage::copyCharaInstance(int dst, int src)
{
    copyCharaInstance(m_charaIntSlots, dst, src);
    copyCharaInstance(m_charaStrSlots, dst, src);
}

void VariableStorage::addChara(int csvNo)
{
		// ADDCHARA takes a CharacterTemplate CSV 番号, not a dense template index.
		// Once loading has established a non-empty template set, unknown numbers are rejected.
		if (csvNo < 0 || (m_charaTemplatesReady && !m_existCsv.isEmpty()
															&& !m_existCsv.contains(csvNo))) return;
		const int index = m_charaList.size();
		m_charaList.append(csvNo);
		seedCharaInstance(index, csvNo);
		// NO:i = 该运行时角色所用的模板号（C# CharacterData.NO）。
		setCharaIntRaw(QStringLiteral("NO"), index, 0, csvNo);
		qDebug() << "[chara] ADDCHARA" << csvNo << "-> index" << index
				 << "CHARANUM" << m_charaList.size();
}

void VariableStorage::addVoidChara()
{
    // GetPseudoChara creates a fresh template with NO 0, not CSV template 0.
    const int index = m_charaList.size();
    eraseCharaInstance(index);
    m_charaList.append(0);
    seedRelation(index, -1, m_csvIntSlots);
    setCharaIntRaw(QStringLiteral("NO"), index, 0, 0);
}

void VariableStorage::delAllChara()
{
    clearCharaList();
}

void VariableStorage::clearCharaList()
{
    m_charaList.clear();
    m_charaSp.clear();
    m_charaIntSlots.clear();
    m_charaStrSlots.clear();
}

bool VariableStorage::delChara(int index)
{
		if (index < 0 || index >= m_charaList.size()) return false;
		m_charaList.removeAt(index);
		m_charaSp.remove(index);
		for (auto it = m_charaSp.begin(); it != m_charaSp.end(); ) {
			if (*it > index) { const int next = *it - 1; it = m_charaSp.erase(it); m_charaSp.insert(next); }
			else ++it;
		}
		QList<int> oldForNew;
		for (int i = 0; i < m_charaList.size(); ++i) oldForNew.append(i < index ? i : i + 1);
		remapCharaInstances(m_charaIntSlots, oldForNew);
		remapCharaInstances(m_charaStrSlots, oldForNew);
		qDebug() << "[chara] DELCHARA index" << index << "CHARANUM" << m_charaList.size();
		return true;
}

void VariableStorage::addSpChara(int csvNo)
{
		if (csvNo < 0 || (m_charaTemplatesReady && !m_existCsv.isEmpty()
															&& !m_existCsv.contains(csvNo))) return;
		const int index = m_charaList.size();
		m_charaList.append(csvNo);
		seedCharaInstance(index, csvNo);
        setCharaIntRaw(QStringLiteral("NO"), index, 0, csvNo);
		m_charaSp.insert(index);
		qDebug() << "[chara] ADDSPCHARA" << csvNo << "-> index" << index;
}

void VariableStorage::swapChara(int a, int b)
{
		if (a < 0 || b < 0 || a >= m_charaList.size() || b >= m_charaList.size() || a == b) return;
		m_charaList.swapItemsAt(a, b);
		swapCharaInstances(m_charaIntSlots, a, b);
		swapCharaInstances(m_charaStrSlots, a, b);
		const bool sa = m_charaSp.contains(a);
		const bool sb = m_charaSp.contains(b);
		if (sa != sb) {
			if (sa) { m_charaSp.remove(a); m_charaSp.insert(b); }
			else    { m_charaSp.remove(b); m_charaSp.insert(a); }
		}
}

void VariableStorage::copyChara(int src, int dst)
{
		if (dst < 0 || src < 0 || dst >= m_charaList.size() || src >= m_charaList.size()) return;
		m_charaList[dst] = m_charaList[src];
		copyCharaInstance(dst, src);
		if (m_charaSp.contains(src)) m_charaSp.insert(dst);
		else m_charaSp.remove(dst);
}

void VariableStorage::addCopyChara(int src)
{
		if (src < 0 || src >= m_charaList.size()) return;
		const int dst = m_charaList.size();
		m_charaList.append(m_charaList.at(src));
		copyCharaInstance(dst, src);
		if (m_charaSp.contains(src)) m_charaSp.insert(dst);
}

void VariableStorage::pickupChara(const QList<int>& indexes)
{
        QList<int> oldForNew;
        QSet<int> picked;
        QList<int> newList;
        QSet<int> newSp;
        for (int i : indexes) {
            if (i < 0 || i >= m_charaList.size() || picked.contains(i)) continue;
            picked.insert(i);
            oldForNew.append(i);
            newList.append(m_charaList.at(i));
            if (m_charaSp.contains(i)) newSp.insert(newList.size() - 1);
        }
        // References follow retained characters; removed characters become -1.
        const auto remapReference = [&oldForNew](qint64 old) -> qint64 {
            for (int i = 0; i < oldForNew.size(); ++i)
                if (oldForNew.at(i) == old) return i;
            return -1;
        };
        setTarget(0, remapReference(getTarget(0)));
        setAssi(0, remapReference(getAssi(0)));
        setMaster(0, remapReference(getMaster(0)));
        remapCharaInstances(m_charaIntSlots, oldForNew);
        remapCharaInstances(m_charaStrSlots, oldForNew);
        m_charaList = newList;
        m_charaSp = newSp;
}

VariableStorage::CharacterSnapshot VariableStorage::captureCharacterSnapshot(const QList<int>& indexes) const
{
    CharacterSnapshot result;
    if (indexes.isEmpty()) {
        for (int i = 0; i < m_charaList.size(); ++i)
            result.append({m_charaList.at(i), m_charaSp.contains(i)});
    } else for (int i : indexes) {
        if (i >= 0 && i < m_charaList.size())
            result.append({m_charaList.at(i), m_charaSp.contains(i)});
    }
    return result;
}

bool VariableStorage::decodeCharacterSnapshot(const QString& text, CharacterSnapshot& snapshot)
{
    const auto fields = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (fields.size() % 2) return false;
    CharacterSnapshot next;
    for (int i = 0; i < fields.size(); i += 2) {
        bool okNumber = false, okSpecial = false;
        const int number = fields.at(i).toInt(&okNumber);
        const int special = fields.at(i + 1).toInt(&okSpecial);
        if (!okNumber || number < 0 || !okSpecial || (special != 0 && special != 1)) return false;
        next.append({number, special != 0});
    }
    snapshot = std::move(next);
    return true;
}

QString VariableStorage::serializeCharacterSnapshot(const CharacterSnapshot& snapshot)
{
    QStringList fields;
    for (const auto& entry : snapshot)
        fields << QString::number(entry.number) << (entry.special ? QStringLiteral("1") : QStringLiteral("0"));
    return fields.join(QLatin1Char(' '));
}

void VariableStorage::appendCharacterSnapshot(const CharacterSnapshot& snapshot)
{
    // During CSV/load setup, raw character values may have been written while
    // no runtime list existed yet. Those blocks are keyed by CSV number. Take
    // that source before appending any runtime instances: otherwise a later
    // CSV number equal to an earlier runtime index would copy the wrong block.
    const bool importingTemplateBlocks = m_charaList.isEmpty();
    // RESETDATA clears runtime blocks but deliberately keeps CSV templates.
    // Direct test/load imports may instead have pre-list runtime blocks.
    const auto sourceInt = importingTemplateBlocks
        ? (m_charaIntSlots.isEmpty() ? m_csvIntSlots : m_charaIntSlots)
        : QHash<QString, CharaArena<qint64>>{};
    const auto sourceStr = importingTemplateBlocks
        ? (m_charaStrSlots.isEmpty() ? m_csvStrSlots : m_charaStrSlots)
        : QHash<QString, CharaArena<FlatStringValue>>{};
    for (const auto& entry : snapshot) {
        const int index = m_charaList.size();
        m_charaList.append(entry.number);
        seedCharaInstance(index, entry.number);
        if (importingTemplateBlocks) {
            for (auto it = sourceInt.constBegin(); it != sourceInt.constEnd(); ++it) {
                const auto source = it.value().bases.constFind(entry.number);
                if (source == it.value().bases.constEnd()) continue;
                const auto geometry = charaGeometry(it.key());
                auto& target = m_charaIntSlots[it.key()];
                const qint64 base = target.ensureBlock(index, geometry.elementCount);
                if (base < 0) continue;
                for (qint64 i = 0; i < geometry.elementCount; ++i)
                    target.cells[qsizetype(base + i)] = it.value().cells.value(qsizetype(source.value() + i));
            }
            for (auto it = sourceStr.constBegin(); it != sourceStr.constEnd(); ++it) {
                const auto source = it.value().bases.constFind(entry.number);
                if (source == it.value().bases.constEnd()) continue;
                const auto geometry = charaGeometry(it.key());
                auto& target = m_charaStrSlots[it.key()];
                const qint64 base = target.ensureBlock(index, geometry.elementCount);
                if (base < 0) continue;
                for (qint64 i = 0; i < geometry.elementCount; ++i)
                    target.cells[qsizetype(base + i)] = it.value().cells.value(qsizetype(source.value() + i));
            }
        }
        if (importingTemplateBlocks) seedRelation(index, entry.number, sourceInt);
        setCharaIntRaw(QStringLiteral("NO"), index, 0, entry.number);
        if (entry.special) m_charaSp.insert(index);
    }
}

QString VariableStorage::dumpCharaList() const
{
    return serializeCharacterSnapshot(captureCharacterSnapshot());
}

void VariableStorage::appendCharaList(const QString& text)
{
    CharacterSnapshot snapshot;
    if (decodeCharacterSnapshot(text, snapshot)) appendCharacterSnapshot(snapshot);
}

void VariableStorage::resetGlobals()
{
    // Private VariableEvaluator.cs:1171-1172: RemoveEMGlobalData(); RemoveEMStaticData();
    ExtensionSaveAdapter::clear(*this, m_variableConfig, ExtensionSaveAdapter::ResetGroup::Global);
    ExtensionSaveAdapter::clear(*this, m_variableConfig, ExtensionSaveAdapter::ResetGroup::Static);
    resetGlobalVariables();
}

void VariableStorage::resetGlobalVariables()
{
        ++m_slotRevision;
        ++m_geometryRevision;
		// C# ResetGlobalData：只重置 **GLOBAL/GLOBALS 声明的广域变量**。
		// 函数私有变量在这里与广域变量同容器存放，键形如 `段身份\x1f变量名`
		// （段身份 = 脚本名 + 段起点行，见 eravar::segmentKeyText 与 setPrivateScope）——
		// 必须保留，否则 RESETGLOBAL 会把各函数的
		// 私有计数器一并清零（表现为「跨函数累积的统计量丢失」）。
		const auto isPrivateKey = [](const QString& k) {
			return eravar::isPrivateStorageKey(k);
		};
		// C# SetDefaultGlobalValue 只重置 GLOBAL/GLOBALS（内建数组）+ 用户 #GLOBAL/#GLOBALS；
		// **内建系统/字符串变量（DAY/FLAG/UP/…/STR/RESULTS…）不在重置之列**。
		// 此前是「非私有键一律 erase」，会把内建字符串数组 STR（Str.csv 的数据）
		// 和 RESULTS 一并清掉 —— eraTW 的 %STR:(…)% 场所名、RETURNF 的 RESULTS 会失效。
		static const QSet<QString> kPreservedBuiltinStrings = {
			QStringLiteral("STR"),      QStringLiteral("RESULTS"), QStringLiteral("SAVESTR"),
			QStringLiteral("TSTR"),     QStringLiteral("CSTR"),    QStringLiteral("SAVEDATA_TEXT"),
		};
		const auto isPreservedBuiltin = [&](const QString& k) {
			const QString up = eraUpperKey(k);
			// CSV 名表（<VAR>NAME：ABLNAME/TALENTNAME/DAYNAME/…）是装载期由 CSV
			// 建立的常量数据，不属于 GLOBAL/GLOBALS，RESETGLOBAL 不应清空
			// （C# SetDefaultGlobalValue 只重置 GLOBAL/GLOBALS + 用户广域变量）。
			if (up.endsWith(QLatin1String("NAME"))) return true;
			return hasSystemVariable(k) || kPreservedBuiltinStrings.contains(up);
		};
		const auto purge = [&](auto& map) {
			for (auto it = map.begin(); it != map.end(); ) {
				if (isPrivateKey(it->first) || isPreservedBuiltin(it->first)) ++it;
				else it = map.erase(it);
			}
		};
		purge(m_intSlots);
		purge(m_strSlots);
		// 外接几何随容器一起作废（没有容器的形状不是形状）。
		for (auto it = m_geometries.begin(); it != m_geometries.end(); ) {
			if (it.value().authoritative) ++it;
			else it = m_geometries.erase(it);
		}
		qDebug() << "[global] RESETGLOBAL（保留函数私有变量）";
}

// ================= RESETDATA / 新开游戏 =================
// 把 ERB/ERH 里声明过的变量恢复成初值（C# SetDefaultValue + SetDefaultLocalValue）。
// RESETDATA 与读档（applyBinarySave 的 normal 分支）共用：FL3.8 有 18515 个声明、
// 合计约 400 万个元素，写法要克制：
//   · 存储键每个声明只解析一次（setGlobal*D 内部每次都走 storageName）
//   · 1 维走 memset 批量清零，只覆盖写了初值的前几项
//   · 2/3 维先按维数扩好表再按下标直写（coordinates() 每个元素都会分配一个
//     QList，400 万次分配在 -O0 下就要 0.7 秒）
//   · 声明列表走 declarationsRef()（每次重建是 18515 项的整表拷贝）
void VariableStorage::restoreDeclaredDefaults()
{
	if (!m_saveVariableTable) return;
	for (const VariableDecl& d : m_saveVariableTable->declarationsRef()) {
		if (d.isConst || d.isReference || d.isCharaData || d.isGlobal || d.isArg) continue;
		// Some callers attach declarations directly before resolveDimensions(). Keep
		// those valid declarations usable while retaining the same bounded shape check.
		qint64 declaredCount = d.elementCount;
		const QList<int> dims = d.lengths.isEmpty() ? QList<int>{1} : d.lengths;
		if (declaredCount <= 0) declaredCount = erasave::shapeCount(dims);
		if (declaredCount <= 0 || declaredCount > kMaxMultiDimElements) continue;
		// 与 setPrivateScope / computeVariableAccess 同一个构造点（分隔符只在那里出现）。
		const QString key = d.scope == VarScope::Local
			? eravar::makePrivateStorageKey(d.scopeKey, d.name)
			: d.name.toUpper();
		// key 已经是存储键（私有名 = 段身份\x1fNAME 复合键）：不再按当前帧解析。
		const QString storageKey = resolvedStorageName(key, eravar::kGlobalScope);
		const int count = int(declaredCount);
        const int defaultCount = d.type == OperandType::Str ? int(d.defaultStr.size())
            : d.type == OperandType::Float ? int(d.defaultFloat.size()) : int(d.defaultInt.size());
		// 声明过的变量（1D 与多维同一容器）：整条扁平序列 = dims 的乘积。
        if (d.type == OperandType::Str) {
            auto& vec = m_strSlots[storageKey];
			if (vec.size() < count) vec.resize(count);
			std::fill_n(vec.begin(), count, FlatStringValue{});
			const int n = qMin(count, defaultCount);
			for (int i = 0; i < n; ++i) vec[i] = FlatStringValue(d.defaultStr.at(i));
        } else if (d.type == OperandType::Float) {
            auto& vec = m_floatSlots[storageKey];
            if (vec.size() < count) vec.resize(count, 0.0);
            std::fill(vec.begin(), vec.end(), 0.0);
            const int n = qMin(count, defaultCount);
            for (int i = 0; i < n; ++i) vec[i] = d.defaultFloat.at(i);
        } else {
            auto& vec = m_intSlots[storageKey];
            if (vec.size() < count) vec.resize(count, 0);
            if (count > 0) std::memset(vec.data(), 0, size_t(count) * sizeof(qint64));
            const int n = qMin(count, defaultCount);
            for (int i = 0; i < n; ++i) vec[i] = d.defaultInt.at(i);
        }
	}
}

void VariableStorage::resetForNewGame()
{
        // Private VariableEvaluator.cs:1154: RemoveEMSaveData(); GLOBAL/STATIC survive.
        ExtensionSaveAdapter::clear(*this, m_variableConfig, ExtensionSaveAdapter::ResetGroup::Save);
		// 对齐 C# VariableEvaluator.ResetData：SetDefaultValue(全部变量) + CharacterList.Clear()。
		// 保留：NAME 表、STR 等 CSV 装载期「默认值」数据、CSV 模板快照（ADDCHARA 重新
		// 填充角色时仍要用）；清除：全部运行时数值（内建整型数组、用户广域、角色运行时
		// 数据、本地槽）。
		// C# ResetData deliberately keeps GLOBAL/GLOBALS alive. Preserve both
		// built-ins and declared #GLOBAL variables while clearing ordinary data.
		const QSet<QString> globalNames = [&] {
			QSet<QString> names{QStringLiteral("GLOBAL"), QStringLiteral("GLOBALS")};
			if (m_saveVariableTable) for (const VariableDecl& d : m_saveVariableTable->declarationsRef())
				if (d.isGlobal) names.insert(d.name.toUpper());
			return names;
		}();
        const auto keep = [&](const auto& map) {
            std::decay_t<decltype(map)> result;
            for (const auto& [key, cells] : map)
                if (globalNames.contains(key)) result.emplace(key, cells);
            return result;
        };
		const auto keptInt = keep(m_intSlots);
		const auto keptFloat = keep(m_floatSlots);
		const auto keptStr = keep(m_strSlots);
		// m_existCsv describes the loaded CharacterTemplate set, which survives
		// RESETDATA and is only cleared by clearForReload().
		const QSet<int> loadedCsv = m_existCsv;
		clearCharaList();
		resetGlobalVariables(); // 仅变量槽；不能触发 RESETGLOBAL 的 EM GLOBAL/STATIC 清理
		const auto zero = [](QList<qint64>& list) { list.fill(0); };
		for (QList<qint64>* p : { &m_day, &m_money, &m_time, &m_item, &m_itemsales,
		     &m_noitem, &m_bought, &m_pband, &m_flag, &m_tflag, &m_target,
		     &m_master, &m_player, &m_assi, &m_assiplay, &m_up, &m_down,
		     &m_losebase, &m_palamlv, &m_explv, &m_ejac, &m_prevcom,
		     &m_selectcom, &m_nextcom, &m_result, &m_count, &m_a, &m_b, &m_c }) {
			zero(*p);
		}
		// PALAMLV/EXPLV 的默认值表非零 —— SetDefaultValue 语义是恢复默认值
		restoreReplaceDefaults();
		m_systemIntVars.clear();
		m_systemStrVars.clear();
		// 函数私有静态变量（键形如 `段身份\x1f变量名`，#DIM 静态局部）也要回默认
		// —— 对齐 C# ResetData 的 SetDefaultLocalValue。RESETGLOBAL 保留它们
		//（跨函数累积的统计量），但 ResetData 是「整个游戏回默认」，必须清。
		// 此前不清 -> eraTW 之类重开游戏后静态计数器继承上一周目。
		const auto purgePrivate = [&](auto& map) {
			for (auto it = map.begin(); it != map.end(); ) {
				if (eravar::isPrivateStorageKey(it->first)) it = map.erase(it);
				else ++it;
			}
		};
		purgePrivate(m_intSlots);
		purgePrivate(m_strSlots);
		// `#DIM DYNAMIC` 的调用栈快照同样作废：QUIT/报错中断的调用不会走
		// leaveDynamicPrivateScope，快照会挂在栈里；重开游戏后这些「上一层
		// 调用的值」既不会再用到，也永远等不到配对的 leave —— 留着只是一份
		// 按「中断次数 × 每次调用的 DYNAMIC 变量数」增长的死数据。
		m_dynamicPrivateStack.clear();
		for (auto it = m_geometries.begin(); it != m_geometries.end(); ) {
			if (it.value().authoritative) ++it;
			else it = m_geometries.erase(it);   // 外接几何随容器作废
		}
		// 私有名表是**装载期元数据**（脚本声明的一部分），不是每局数据：
		// RESETDATA 不能清掉它 —— 安装后 setPrivateScope 已不再建表，清掉就会让
		// 所有私有名静默退化成裸名（又是另一个变量）。未安装（测试手工路径）时
		// 保持旧行为清空。
		if (!m_privateTableInstalled) m_privateNames.clear();
		m_privateScopeId = eravar::kGlobalScope;

		restoreDeclaredDefaults();
		// 角色实例数据在 RESETDATA 时销毁；CSV 模板快照独立保留，后续 ADDCHARA
		// 会按实例逐块复制模板初值。
		m_charaIntSlots.clear();
		m_charaStrSlots.clear();
		m_existCsv = loadedCsv;
		// 运行期才长出来的角色几何（无声明）随运行时数据一起作废；
		// 声明/CSV 定形的几何保留（快照仍按同一几何解释）。
		for (auto it = m_charaGeometries.begin(); it != m_charaGeometries.end(); ) {
			if (it.value().authoritative) ++it;
			else it = m_charaGeometries.erase(it);
		}
		// 本地槽（LOCAL/ARG/LOCALS/ARGS）与形参
		m_localIntVars.fill(0);
		m_argIntVars.fill(0);
		m_localStrVars.fill(FlatStringValue{});
		m_argStrVars.fill(FlatStringValue{});
		m_localFloatVars.fill(0.0);
		m_argFloatVars.fill(0.0);
		++m_floatResetGeneration;
		m_parameters.clear();
		noteFrameNamesChanged();
		const auto restore = [](auto& map, const auto& saved) {
			for (const auto& [key, values] : saved) map.insert_or_assign(key, values);
		};
		restore(m_intSlots, keptInt);
		restore(m_strSlots, keptStr);
		qDebug() << "[var] RESETDATA 变量回默认值，角色列表已清空";
}

// ================= CSV 模板快照 =================
// 装载角色 CSV 之后调用一次：把当前角色存储整体复制为「模板」。
// 此后 CSV* 函数读快照，脚本对 VAR:角色:下标 的修改不再影响模板值。
void VariableStorage::snapshotCharaTemplates()
{
		// 模板快照按 CSV 番号保留；运行时实例块从此与模板彻底分离。
		if (m_charaList.isEmpty()) {
			m_csvIntSlots = m_charaIntSlots;
			m_csvStrSlots = m_charaStrSlots;
		} else {
			m_csvIntSlots.clear();
			m_csvStrSlots.clear();
			for (auto it = m_charaIntSlots.constBegin(); it != m_charaIntSlots.constEnd(); ++it) {
				const auto geometry = charaGeometry(it.key());
				auto& target = m_csvIntSlots[it.key()];
				for (auto b = it.value().bases.constBegin(); b != it.value().bases.constEnd(); ++b) {
					const int csvNo = m_charaList.value(b.key(), -1);
					if (csvNo < 0 || target.bases.contains(csvNo)) continue;
					const qint64 base = target.ensureBlock(csvNo, geometry.elementCount);
					for (qint64 i = 0; i < geometry.elementCount; ++i)
						target.cells[qsizetype(base + i)] = it.value().cells.value(qsizetype(b.value() + i));
				}
			}
			for (auto it = m_charaStrSlots.constBegin(); it != m_charaStrSlots.constEnd(); ++it) {
				const auto geometry = charaGeometry(it.key());
				auto& target = m_csvStrSlots[it.key()];
				for (auto b = it.value().bases.constBegin(); b != it.value().bases.constEnd(); ++b) {
					const int csvNo = m_charaList.value(b.key(), -1);
					if (csvNo < 0 || target.bases.contains(csvNo)) continue;
					const qint64 base = target.ensureBlock(csvNo, geometry.elementCount);
					for (qint64 i = 0; i < geometry.elementCount; ++i)
						target.cells[qsizetype(base + i)] = it.value().cells.value(qsizetype(b.value() + i));
				}
			}
		}
        // Compatibility callers can snapshot actual runtime instances. In
        // that case every cell is an explicit value, rather than sparse CSV.
        if (!m_charaList.isEmpty()) {
            m_csvRelationIndices.clear();
            const auto relation = m_csvIntSlots.constFind(QStringLiteral("RELATION"));
            if (relation != m_csvIntSlots.constEnd()) {
                const qint64 count = charaGeometry(QStringLiteral("RELATION")).elementCount;
                for (auto it = relation.value().bases.constBegin(); it != relation.value().bases.constEnd(); ++it)
                    for (qint64 i = 0; i < count; ++i)
                        m_csvRelationIndices[it.key()].insert(int(i));
            }
        }
		m_charaIntSlots.clear();
		m_charaStrSlots.clear();
		m_charaTemplatesReady = true;
		qDebug() << "[chara] CSV 模板快照：整型变量" << m_csvIntSlots.size()
				 << "字符串" << m_csvStrSlots.size();
}

// CSV*：读**模板快照**。快照与运行时同布局（快照时连基址表一起复制），
// 所以取址公式仍是同一个 CharaArena::slotOf —— 这里的角色号是模板号。
qint64 VariableStorage::csvCharaInt(const QString& name, int charaId, int index) const
{
		if (charaId < 0 || index < 0) return 0;
		const QString storageKey = storageName(name, eravar::kGlobalScope);
		const auto it = m_csvIntSlots.constFind(storageKey);
		if (it == m_csvIntSlots.constEnd()) return 0;
		const qint64 slot = it.value().slotOf(charaId, index);
		if (slot < 0 || slot >= it.value().cells.size()) return 0;
		return it.value().cells.at(qsizetype(slot));
}

QString VariableStorage::csvCharaStr(const QString& name, int charaId, int index) const
{
		if (charaId < 0 || index < 0) return QString();
		const QString storageKey = storageName(name, eravar::kGlobalScope);
		const auto it = m_csvStrSlots.constFind(storageKey);
		if (it == m_csvStrSlots.constEnd()) return QString();
		const qint64 slot = it.value().slotOf(charaId, index);
		if (slot < 0 || slot >= it.value().cells.size()) return QString();
		return it.value().cells.at(qsizetype(slot)).text;
}

// ================= 角色数据变量（CHARADATA） =================
void VariableStorage::registerCharaDataVariable(const QString &name, bool isString,
                                                int elementDimension,
                                                const QString &sourceScript)
{
		if (name.isEmpty()) return;
		qDebug() << "[var] registerCharaData" << name << "str =" << isString
				 << "dim =" << elementDimension;
		CharaDataInfo info;
		info.isString = isString;
		info.dimension = qBound(0, elementDimension, 2);
		info.sourceScript = sourceScript;
		auto &contributions = m_charaDataVars[eraUpperKey(name)];
		contributions.removeIf([&sourceScript](const CharaDataInfo &previous) {
			return previous.sourceScript == sourceScript;
		});
		contributions.append(info);
}

void VariableStorage::removeCharaDataDeclarationsFrom(const QString &sourceScript)
{
		if (sourceScript.isEmpty()) return;
		for (auto it = m_charaDataVars.begin(); it != m_charaDataVars.end();) {
			it.value().removeIf([&sourceScript](const CharaDataInfo &info) {
				return info.sourceScript == sourceScript;
			});
			if (it.value().isEmpty()) it = m_charaDataVars.erase(it);
			else ++it;
		}
}

std::optional<VariableStorage::CharaDataInfo> VariableStorage::charaDataInfo(
    const QString& nameOrKey) const
{
    // A private storage key carries the token's owner. Its declaration, rather
    // than the last bare-name registration from another function, owns the
    // character element type and dimension (VariableParser.ReduceVariable).
    QString owner, name;
    eravar::splitPrivateStorageKey(eraUpperKey(nameOrKey), owner, name);
    if (m_saveVariableTable) {
        if (const auto* declaration = m_saveVariableTable->find(name, owner)) {
            if (!declaration->isCharaData) return std::nullopt;
            return CharaDataInfo{declaration->type == OperandType::Str,
                                 declaration->dimension, declaration->sourceScript};
        }
    }
    const auto it = m_charaDataVars.constFind(eraUpperKey(nameOrKey));
    if (it == m_charaDataVars.constEnd()) return std::nullopt;
    return it.value().last();
}

bool VariableStorage::isCharaDataVariable(const QString &name) const
{
    return charaDataInfo(name).has_value();
}

bool VariableStorage::isCharaDataString(const QString &name) const
{
    const auto info = charaDataInfo(name);
    return info && info->isString;
}

int VariableStorage::charaDataDimension(const QString &name) const
{
    const auto info = charaDataInfo(name);
    return info ? info->dimension : 0;
}

// 实参规约（对齐 C# VariableParser.ReduceVariable）：
//   · 参数足够（>= 1 + 元素维数）→ 第 1 个是角色号，其余是元素下标
//   · 参数不足（省略了角色维）→ 角色号取 TARGET，其余是元素下标
//   · 完全没有参数 → 角色号取 TARGET，元素下标补 0
void VariableStorage::reduceCharaArgs(const QString &name, const QList<int> &indices,
                                      int &charaId, QList<int> &elements) const
{
		const int dim = charaDataDimension(name);
		const int total = dim + 1;
		elements.clear();
		int offset = 0;
		if (indices.size() >= total) {
				charaId = indices.at(0);
				offset = 1;
		} else {
				charaId = static_cast<int>(getSystemVariable(QStringLiteral("TARGET"), 0));
		}
		if (charaId < 0) charaId = 0;
		for (int i = 0; i < dim; ++i) {
				const int src = offset + i;
				elements.append(src < indices.size() ? indices.at(src) : 0);
		}
}

// ================= 本地变量实现 =================
void VariableStorage::setLocalInt(int index, qint64 value)
{
		if (index < 0) {
				return;
		}
		if (index >= m_localIntVars.size()) {
				m_localIntVars.resize(index + 1);
				m_localStrVars.resize(index + 1);
		}
		m_localIntVars[index] = value;
}

qint64 VariableStorage::getLocalInt(int index) const
{
		if (index >= 0 && index < m_localIntVars.size()) {
				return m_localIntVars.at(index);
		}
		return 0;
}

void VariableStorage::ensureLocalSize(int n)
{
		if (n > m_localIntVars.size()) m_localIntVars.resize(n);
		if (n > m_localStrVars.size()) m_localStrVars.resize(n);
}

void VariableStorage::setLocalStr(int index, const QString &value)
{
		if (index < 0) {
				return;
		}
		if (index >= m_localStrVars.size()) {
				m_localIntVars.resize(index + 1);
				m_localStrVars.resize(index + 1);
		}
		m_localStrVars[index] = FlatStringValue(value);
}

QString VariableStorage::getLocalStr(int index) const
{
		if (index >= 0 && index < m_localStrVars.size()) {
				return m_localStrVars.at(index).text;
		}
		return QString();
}

void VariableStorage::initializeFloatFrame(int localFloatSize, qint64 argFloatSize)
{
    const int localDefault = m_variableConfig.getSize1D(QStringLiteral("LOCALF"));
    const int argDefault = m_variableConfig.getSize1D(QStringLiteral("ARGF"));
    const qint64 localLength = localDefault > 0 ? (localFloatSize > 0 ? localFloatSize : localDefault) : 0;
    const qint64 argLength = argDefault > 0 ? qMax<qint64>(argDefault, argFloatSize) : 0;
    if (localLength > kMaxMultiDimElements || argLength > kMaxMultiDimElements)
        throw std::runtime_error("LOCALF/ARGF frame size exceeds the element limit");
    m_localFloatVars = QList<double>(qsizetype(localLength), 0.0);
    m_argFloatVars = QList<double>(qsizetype(argLength), 0.0);
}

bool VariableStorage::setArgFloat(int index, double value)
{
    if (index < 0 || index >= m_argFloatVars.size()) return false;
    m_argFloatVars[index] = value;
    return true;
}

// ---- 函数实参 ARG / ARGS（与 LOCAL / LOCALS 分离，见头文件说明）----
void VariableStorage::setArgInt(int index, qint64 value)
{
		if (index < 0) return;
		if (index >= m_argIntVars.size()) m_argIntVars.resize(index + 1);
		m_argIntVars[index] = value;
}

qint64 VariableStorage::getArgInt(int index) const
{
		return (index >= 0 && index < m_argIntVars.size()) ? m_argIntVars.at(index) : 0;
}

void VariableStorage::setArgStr(int index, const QString& value)
{
		if (index < 0) return;
		if (index >= m_argStrVars.size()) m_argStrVars.resize(index + 1);
		m_argStrVars[index] = FlatStringValue(value);
}

QString VariableStorage::getArgStr(int index) const
{
		return (index >= 0 && index < m_argStrVars.size()) ? m_argStrVars.at(index).text : QString();
}

void VariableStorage::setLocalAlias(const QString &name, int index){
		if (!name.isEmpty() && index >= 0) {
				m_localAliases.insert(eraUpperKey(name), index);
				noteFrameNamesChanged();
		}
}

int VariableStorage::localAliasIndex(const QString &name) const
{
		return m_localAliases.value(eraUpperKey(name), -1);
}

// ================= System variable implementations =================
void VariableStorage::setDay(int index, qint64 value) { if (index >= 0 && index < m_day.size()) m_day[index] = value; }
qint64 VariableStorage::getDay(int index) const { return (index >= 0 && index < m_day.size()) ? m_day.at(index) : 0; }

void VariableStorage::setMoney(int index, qint64 value) { if (index >= 0 && index < m_money.size()) m_money[index] = value; }
qint64 VariableStorage::getMoney(int index) const { return (index >= 0 && index < m_money.size()) ? m_money.at(index) : 0; }

void VariableStorage::setTime(int index, qint64 value) { if (index >= 0 && index < m_time.size()) m_time[index] = value; }
qint64 VariableStorage::getTime(int index) const { return (index >= 0 && index < m_time.size()) ? m_time.at(index) : 0; }

void VariableStorage::setItem(int index, qint64 value) { if (index >= 0 && index < m_item.size()) m_item[index] = value; }
qint64 VariableStorage::getItem(int index) const { return (index >= 0 && index < m_item.size()) ? m_item.at(index) : 0; }

void VariableStorage::setItemsales(int index, qint64 value) { if (index >= 0 && index < m_itemsales.size()) m_itemsales[index] = value; }
qint64 VariableStorage::getItemsales(int index) const { return (index >= 0 && index < m_itemsales.size()) ? m_itemsales.at(index) : 0; }

void VariableStorage::setItemprice(int index, qint64 value) { if (index >= 0 && index < m_itemprice.size()) m_itemprice[index] = value; }
qint64 VariableStorage::getItemprice(int index) const { return (index >= 0 && index < m_itemprice.size()) ? m_itemprice.at(index) : 0; }

void VariableStorage::resetItemprice()
{
		const int n = m_variableConfig.getSize1D(QStringLiteral("ITEMPRICE"));
		m_itemprice.assign(n > 0 ? n : 0, 0);
}

void VariableStorage::setNoitem(int index, qint64 value) { if (index >= 0 && index < m_noitem.size()) m_noitem[index] = value; }
qint64 VariableStorage::getNoitem(int index) const { return (index >= 0 && index < m_noitem.size()) ? m_noitem.at(index) : 0; }

void VariableStorage::setBought(int index, qint64 value) { if (index >= 0 && index < m_bought.size()) m_bought[index] = value; }
qint64 VariableStorage::getBought(int index) const { return (index >= 0 && index < m_bought.size()) ? m_bought.at(index) : 0; }

void VariableStorage::setPband(int index, qint64 value) { if (index >= 0 && index < m_pband.size()) m_pband[index] = value; }
qint64 VariableStorage::getPband(int index) const { return (index >= 0 && index < m_pband.size()) ? m_pband.at(index) : 0; }

void VariableStorage::setFlag(int index, qint64 value) { if (index >= 0 && index < m_flag.size()) m_flag[index] = value; }
qint64 VariableStorage::getFlag(int index) const { return (index >= 0 && index < m_flag.size()) ? m_flag.at(index) : 0; }

void VariableStorage::setTflag(int index, qint64 value) { if (index >= 0 && index < m_tflag.size()) m_tflag[index] = value; }
qint64 VariableStorage::getTflag(int index) const { return (index >= 0 && index < m_tflag.size()) ? m_tflag.at(index) : 0; }

void VariableStorage::setTarget(int index, qint64 value) { if (index >= 0 && index < m_target.size()) m_target[index] = value; }
qint64 VariableStorage::getTarget(int index) const { return (index >= 0 && index < m_target.size()) ? m_target.at(index) : 0; }

void VariableStorage::setMaster(int index, qint64 value) { if (index >= 0 && index < m_master.size()) m_master[index] = value; }
qint64 VariableStorage::getMaster(int index) const { return (index >= 0 && index < m_master.size()) ? m_master.at(index) : 0; }

void VariableStorage::setPlayer(int index, qint64 value) { if (index >= 0 && index < m_player.size()) m_player[index] = value; }
qint64 VariableStorage::getPlayer(int index) const { return (index >= 0 && index < m_player.size()) ? m_player.at(index) : 0; }

void VariableStorage::setAssi(int index, qint64 value) { if (index >= 0 && index < m_assi.size()) m_assi[index] = value; }
qint64 VariableStorage::getAssi(int index) const { return (index >= 0 && index < m_assi.size()) ? m_assi.at(index) : 0; }

void VariableStorage::setAssiplay(int index, qint64 value) { if (index >= 0 && index < m_assiplay.size()) m_assiplay[index] = value; }
qint64 VariableStorage::getAssiplay(int index) const { return (index >= 0 && index < m_assiplay.size()) ? m_assiplay.at(index) : 0; }

void VariableStorage::setUp(int index, qint64 value) { if (index >= 0 && index < m_up.size()) m_up[index] = value; }
qint64 VariableStorage::getUp(int index) const { return (index >= 0 && index < m_up.size()) ? m_up.at(index) : 0; }

void VariableStorage::setDown(int index, qint64 value) { if (index >= 0 && index < m_down.size()) m_down[index] = value; }
qint64 VariableStorage::getDown(int index) const { return (index >= 0 && index < m_down.size()) ? m_down.at(index) : 0; }

void VariableStorage::setLosebase(int index, qint64 value) { if (index >= 0 && index < m_losebase.size()) m_losebase[index] = value; }
qint64 VariableStorage::getLosebase(int index) const { return (index >= 0 && index < m_losebase.size()) ? m_losebase.at(index) : 0; }

void VariableStorage::setPalamlv(int index, qint64 value) { if (index >= 0 && index < m_palamlv.size()) m_palamlv[index] = value; }
qint64 VariableStorage::getPalamlv(int index) const { return (index >= 0 && index < m_palamlv.size()) ? m_palamlv.at(index) : 0; }

void VariableStorage::setExplv(int index, qint64 value) { if (index >= 0 && index < m_explv.size()) m_explv[index] = value; }
qint64 VariableStorage::getExplv(int index) const { return (index >= 0 && index < m_explv.size()) ? m_explv.at(index) : 0; }

void VariableStorage::setEjac(int index, qint64 value) { if (index >= 0 && index < m_ejac.size()) m_ejac[index] = value; }
qint64 VariableStorage::getEjac(int index) const { return (index >= 0 && index < m_ejac.size()) ? m_ejac.at(index) : 0; }

void VariableStorage::setPrevcom(int index, qint64 value) { if (index >= 0 && index < m_prevcom.size()) m_prevcom[index] = value; }
qint64 VariableStorage::getPrevcom(int index) const { return (index >= 0 && index < m_prevcom.size()) ? m_prevcom.at(index) : 0; }

void VariableStorage::setSelectcom(int index, qint64 value) { if (index >= 0 && index < m_selectcom.size()) m_selectcom[index] = value; }
qint64 VariableStorage::getSelectcom(int index) const { return (index >= 0 && index < m_selectcom.size()) ? m_selectcom.at(index) : 0; }

void VariableStorage::setNextcom(int index, qint64 value) { if (index >= 0 && index < m_nextcom.size()) m_nextcom[index] = value; }
qint64 VariableStorage::getNextcom(int index) const { return (index >= 0 && index < m_nextcom.size()) ? m_nextcom.at(index) : 0; }

void VariableStorage::setResult(int index, qint64 value) { if (index >= 0 && index < m_result.size()) m_result[index] = value; }
qint64 VariableStorage::getResult(int index) const { return (index >= 0 && index < m_result.size()) ? m_result.at(index) : 0; }

const QString& VariableStorage::countName()
{
    static const QString name = QStringLiteral("COUNT");
    return name;
}

bool VariableStorage::usesBuiltinCount(eravar::ScopeId scope) const
{
    const auto& name = countName();
    if (m_parameters.contains(name) || m_references.contains(name)) return false;
    if (m_privateNames.isEmpty()) return true;
    const auto names = m_privateNames.constFind(scope);
    return names == m_privateNames.cend() || !names->contains(name);
}

void VariableStorage::setCount(int index, qint64 value) { if (index >= 0 && index < m_count.size()) m_count[index] = value; }
qint64 VariableStorage::getCount(int index) const { return (index >= 0 && index < m_count.size()) ? m_count.at(index) : 0; }

void VariableStorage::setA(int index, qint64 value) { if (index >= 0 && index < m_a.size()) m_a[index] = value; }
qint64 VariableStorage::getA(int index) const { return (index >= 0 && index < m_a.size()) ? m_a.at(index) : 0; }

void VariableStorage::setB(int index, qint64 value) { if (index >= 0 && index < m_b.size()) m_b[index] = value; }
qint64 VariableStorage::getB(int index) const { return (index >= 0 && index < m_b.size()) ? m_b.at(index) : 0; }

void VariableStorage::setC(int index, qint64 value) { if (index >= 0 && index < m_c.size()) m_c[index] = value; }
qint64 VariableStorage::getC(int index) const { return (index >= 0 && index < m_c.size()) ? m_c.at(index) : 0; }

// ================= Type checking implementations =================
bool VariableStorage::isVariableInteger(const QString &name) const
{
		auto it = m_variableIdentifiers.constFind(eraUpperKey(name));
		return (it != m_variableIdentifiers.constEnd()) ? it.value().isInteger() : false;
}

bool VariableStorage::isVariableString(const QString &name) const
{
		auto it = m_variableIdentifiers.constFind(eraUpperKey(name));
		return (it != m_variableIdentifiers.constEnd()) ? it.value().isString() : false;
}

bool VariableStorage::isVariableLocal(const QString &name) const
{
		auto it = m_variableIdentifiers.constFind(eraUpperKey(name));
		return (it != m_variableIdentifiers.constEnd()) ? it.value().isLocal() : false;
}

bool VariableStorage::isVariableGlobal(const QString &name) const
{
		auto it = m_variableIdentifiers.constFind(eraUpperKey(name));
		return (it != m_variableIdentifiers.constEnd()) ? it.value().isGlobal() : false;
}

bool VariableStorage::isVariableCharacterData(const QString &name) const
{
		auto it = m_variableIdentifiers.constFind(eraUpperKey(name));
		return (it != m_variableIdentifiers.constEnd()) ? it.value().isCharacterData() : false;
}

bool VariableStorage::isVariable1D(const QString &name) const
{
		auto it = m_variableIdentifiers.constFind(eraUpperKey(name));
		return (it != m_variableIdentifiers.constEnd()) ? it.value().is1D() : false;
}

bool VariableStorage::isVariable2D(const QString &name) const
{
		auto it = m_variableIdentifiers.constFind(eraUpperKey(name));
		return (it != m_variableIdentifiers.constEnd()) ? it.value().is2D() : false;
}

bool VariableStorage::isVariable3D(const QString &name) const
{
		auto it = m_variableIdentifiers.constFind(eraUpperKey(name));
		return (it != m_variableIdentifiers.constEnd()) ? it.value().is3D() : false;
}

// ================= Character variable type checking implementations =================
bool VariableStorage::isCharaVariableInteger(const QString &name) const
{
		auto it = m_variableIdentifiers.constFind(eraUpperKey(name));
		return (it != m_variableIdentifiers.constEnd()) ? (it.value().isInteger() && it.value().isCharacterData()) : false;
}

bool VariableStorage::isCharaVariableString(const QString &name) const
{
		auto it = m_variableIdentifiers.constFind(eraUpperKey(name));
		return (it != m_variableIdentifiers.constEnd()) ? (it.value().isString() && it.value().isCharacterData()) : false;
}

bool VariableStorage::isCharaVariable1D(const QString &name) const
{
		auto it = m_variableIdentifiers.constFind(eraUpperKey(name));
		return (it != m_variableIdentifiers.constEnd()) ? (it.value().is1D() && it.value().isCharacterData()) : false;
}

// ================= 全局整型 / 字符串 1D/2D/3D =================
// 三种维数、名字访问与 Raw 访问都是同一对原语（readIntSlot / writeIntSlot、
// readStrSlot / writeStrSlot）的薄包装：维数只体现在 indices 的个数上。
void VariableStorage::setGlobalInt1DInCurrentFrame(const QString &name, int x, qint64 val)
{
		if (x < 0) return;
		setGlobalInt1DRaw(storageNameInCurrentFrame(name), x, val);
}

void VariableStorage::setGlobalStr1DInCurrentFrame(const QString &name, int x, const QString &value)
{
		if (x < 0) return;
		writeStrSlot(storageNameInCurrentFrame(name), {x}, FlatStringValue(value), "写");
}

QString VariableStorage::getGlobalStr1DInCurrentFrame(const QString &name, int x) const
{
        return getGlobalStr1DRaw(storageNameInCurrentFrame(name), x);
}

// VariableKey -> 存储键串：**唯一**的 id 解析入口。
// 热路径：一次 quint64 哈希（(scope<<32)|name）；未命中才做一次拼接并记忆化。
// 存储层仍是 QHash<QString,...>（存档格式逐字节不变），冷路径字符串只在这里产生。
const QString& VariableStorage::storageKeyFor(const eravar::VariableKey& key) const
{
        const quint64 packed = key.packed();
        const auto it = m_storageKeyCache.constFind(packed);
        if (it != m_storageKeyCache.constEnd()) return m_storageKeyStrings[it.value()];
        m_storageKeyStrings.push_back(eravar::storageKeyOf(key));
        m_storageKeyCache.insert(packed, quint32(m_storageKeyStrings.size()) - 1);
        return m_storageKeyStrings.back();
}

QString VariableStorage::getGlobalStr1DRaw(const QString& storageKey, int x) const
{
        if (x < 0) return QString();
        return readStrSlot(storageKey, {x}).text;
}

void VariableStorage::setGlobalStr2DInCurrentFrame(const QString &name, int x, int y, const QString &value)
{
		if (x < 0 || y < 0) return;
		writeStrSlot(storageNameInCurrentFrame(name), {x, y}, FlatStringValue(value), "写");
}

QString VariableStorage::getGlobalStr2DInCurrentFrame(const QString &name, int x, int y) const
{
		if (x < 0 || y < 0) return QString();
		return readStrSlot(storageNameInCurrentFrame(name), {x, y}).text;
}

void VariableStorage::setWindowTitle(const QString& title)
{
    if (m_windowTitle == title) return;
    m_windowTitle = title;
    emit windowTitleChanged(title);
}

void VariableStorage::setSystemStr(const QString &name, int index, const QString &value)
{
		if (index != 0) return;   // 系统字符串变量目前只有单值（RESULTS / SAVEDATA_TEXT）
		m_systemStrVars[eraUpperKey(name)] = FlatStringValue(value);
}

QString VariableStorage::getSystemStr(const QString &name, int index) const
{
		if (index != 0) return QString();
		return m_systemStrVars.value(eraUpperKey(name)).text;
}

qint64 VariableStorage::getGlobalInt1DInCurrentFrame(const QString &name, int x) const
{
		return getGlobalInt1DRaw(storageNameInCurrentFrame(name), x);
}

// ================= Raw 访问族（键已解析；见 variable_storage.h 说明） =================
qint64 VariableStorage::getGlobalInt1DRaw(const QString& storageKey, int x) const
{
		if (x < 0) return 0;
		// 多维变量的「扁平写法」：与 X:i:j:k 共用同一条序列（脚本层由静态检查
		// 要求给足下标；这里是内部/旧路径的统一口径）。
		return readIntSlot(storageKey, {x});
}

qint64 VariableStorage::getGlobalInt2DRaw(const QString& storageKey, int x, int y) const
{
		if (x < 0 || y < 0) return 0;
		return readIntSlot(storageKey, {x, y});
}

qint64 VariableStorage::getGlobalInt3DRaw(const QString& storageKey, int x, int y, int z) const
{
		if (x < 0 || y < 0 || z < 0) return 0;
		return readIntSlot(storageKey, {x, y, z});
}

QString VariableStorage::getGlobalStr2DRaw(const QString& storageKey, int x, int y) const
{
		if (x < 0 || y < 0) return QString();
		return readStrSlot(storageKey, {x, y}).text;
}

QString VariableStorage::getGlobalStr3DRaw(const QString& storageKey, int x, int y, int z) const
{
		if (x < 0 || y < 0 || z < 0) return QString();
		return readStrSlot(storageKey, {x, y, z}).text;
}

void VariableStorage::setGlobalInt1DRaw(const QString& storageKey, int x, qint64 value)
{
		if (x < 0) return;
		writeIntSlot(storageKey, {x}, value, "写");
}

void VariableStorage::setGlobalInt2DRaw(const QString& storageKey, int x, int y, qint64 value)
{
		if (x < 0 || y < 0) return;
		writeIntSlot(storageKey, {x, y}, value, "写");
}

void VariableStorage::setGlobalInt3DRaw(const QString& storageKey, int x, int y, int z, qint64 value)
{
		if (x < 0 || y < 0 || z < 0) return;
		writeIntSlot(storageKey, {x, y, z}, value, "写");
}

// ================= 显式作用域的按名访问 =================
// 生产代码只走这一组：scope 是**必填**参数（没有默认值），因此「用哪个段解析
// 这个名字」在每一行调用上都可读。语义与 *InCurrentFrame 完全一致 —— 后者
// 只是把 scope 写死成 m_privateScopeId 的旧形状，留给测试钉语义。
void VariableStorage::setGlobalInt1D(const QString& name, int x, qint64 val, eravar::ScopeId scope)
{
		if (x < 0) return;
		setGlobalInt1DRaw(storageName(name, scope), x, val);
}

qint64 VariableStorage::getGlobalInt1D(const QString& name, int x, eravar::ScopeId scope) const
{
		return getGlobalInt1DRaw(storageName(name, scope), x);
}

void VariableStorage::setGlobalInt2D(const QString& name, int x, int y, qint64 val,
                                     eravar::ScopeId scope)
{
		if (x < 0 || y < 0) return;
		setGlobalInt2DRaw(storageName(name, scope), x, y, val);
}

qint64 VariableStorage::getGlobalInt2D(const QString& name, int x, int y,
                                       eravar::ScopeId scope) const
{
		if (x < 0 || y < 0) return 0;
		return getGlobalInt2DRaw(storageName(name, scope), x, y);
}

void VariableStorage::setGlobalInt3D(const QString& name, int x, int y, int z, qint64 val,
                                     eravar::ScopeId scope)
{
		if (x < 0 || y < 0 || z < 0) return;
		setGlobalInt3DRaw(storageName(name, scope), x, y, z, val);
}

qint64 VariableStorage::getGlobalInt3D(const QString& name, int x, int y, int z,
                                       eravar::ScopeId scope) const
{
		if (x < 0 || y < 0 || z < 0) return 0;
		return getGlobalInt3DRaw(storageName(name, scope), x, y, z);
}

void VariableStorage::setGlobalStr1D(const QString& name, int x, const QString& value,
                                     eravar::ScopeId scope)
{
		if (x < 0) return;
		writeStrSlot(storageName(name, scope), {x}, FlatStringValue(value), "写");
}

QString VariableStorage::getGlobalStr1D(const QString& name, int x, eravar::ScopeId scope) const
{
		return getGlobalStr1DRaw(storageName(name, scope), x);
}

void VariableStorage::setGlobalStr2D(const QString& name, int x, int y, const QString& value,
                                     eravar::ScopeId scope)
{
		if (x < 0 || y < 0) return;
		writeStrSlot(storageName(name, scope), {x, y}, FlatStringValue(value), "写");
}

QString VariableStorage::getGlobalStr2D(const QString& name, int x, int y,
                                        eravar::ScopeId scope) const
{
		if (x < 0 || y < 0) return QString();
		return readStrSlot(storageName(name, scope), {x, y}).text;
}

void VariableStorage::setGlobalInt2DInCurrentFrame(const QString &name, int x, int y, qint64 val)
{
		setGlobalInt2DRaw(storageNameInCurrentFrame(name), x, y, val);
}

qint64 VariableStorage::getGlobalInt2DInCurrentFrame(const QString &name, int x, int y) const
{
		if (x < 0 || y < 0) return 0;
		return getGlobalInt2DRaw(storageNameInCurrentFrame(name), x, y);
}

// ================= 角色整型 3D 实现 =================
void VariableStorage::setCharaInt3D(const QString &name, int charaId, int x, int y, qint64 value)
{
		if (charaId < 0 || x < 0 || y < 0) return;
		writeCharaIntSlot(storageName(name, eravar::kGlobalScope), charaId, {x, y}, value);
}

qint64 VariableStorage::getCharaInt3D(const QString &name, int charaId, int x, int y) const
{
		if (charaId < 0 || x < 0 || y < 0) return 0;
		return readCharaIntSlot(storageName(name, eravar::kGlobalScope), charaId, {x, y});
}

// ================= Save/Load Methods =================
bool VariableStorage::saveVariables(const QString &path) const
{
		qWarning() << QCoreApplication::translate("LoadWarnings", "[var] saveVariables 是未实现的占位（Phase 6）:") << path;
		// Implementation will be added in Phase 6
		// For now, just return true to indicate it's a placeholder
		return true;
}

bool VariableStorage::loadVariables(const QString &path)
{
		qWarning() << QCoreApplication::translate("LoadWarnings", "[var] loadVariables 是未实现的占位（Phase 6）:") << path;
		// Implementation will be added in Phase 6
		// For now, just return true to indicate it's a placeholder
		return true;
}

// ================= System Variable Access by Name =================
bool VariableStorage::hasSystemVariable(const QString &name) const
{
		// 「有存储通道的系统变量」名单与装载期变量分词共用同一份
		//（sysvar::systemStorageNames —— **新增系统变量必须同步那里**）：
		// 漏在这里会让运行期把它当成用户全局变量（退回 m_intSlots）——
		// ITEMPRICE 就是这样变成恒 0 的（装载期写常量容器、读取走用户全局槽）。
		// 先经 REF 形参别名解析（`#DIM REF X` ← 系统变量实参），再判名。
		return sysvar::systemStorageNames().contains(systemVariableName(name));
}

// ---- 数组指令的元素读写（1D，名字可能是用户数组或系统数组）----
// 见 variable_storage.h 的说明：系统数组（RESULT/RESULTS/LOCAL/ARG/…）的
// 真实存储不在 m_intSlots 里，裸槽位读写会落进同名影子容器。
qint64 VariableStorage::getIntElement1D(const QString& name, int x,
                                        eravar::ScopeId scope) const
{
		if (x < 0) return 0;
        return readIntByName(name, {x}, scope);
}

void VariableStorage::setIntElement1D(const QString& name, int x, qint64 value,
                                      eravar::ScopeId scope)
{
		if (x < 0) return;
        writeIntByName(name, {x}, value, scope);
}

QString VariableStorage::getStrElement1D(const QString& name, int x,
                                         eravar::ScopeId scope) const
{
    return getStringSlot(name, {x}, scope).text;
}

void VariableStorage::setStrElement1D(const QString& name, int x, const QString& value,
                                      eravar::ScopeId scope)
{
    setStringSlot(name, {x}, FlatStringValue(value), scope);
}

qint64 VariableStorage::getSystemVariable(const QString &name, int index) const
{
        return readSystemIntKey(systemVariableName(name), index);
}

namespace {
// 系统整型变量名的分派 id。原先读写各挂一条 33 / 32 项的 `key == "DAY"` 顺序
// 比较链（每项都 strlen + 逐字符比），一次系统变量访问平均要走十几项。改成
// 建表一次哈希 + switch：键集合与两条链的并集相同，仍按 `QString == "字面量"`
// 的大小写敏感语义匹配，未命中原样落到链尾（读返回 0、写忽略）。
enum class SysIntKey : unsigned char {
    Unknown = 0,
    Day,
    Money,
    Time,
    Item,
    Itemsales,
    Itemprice,
    Noitem,
    Bought,
    Pband,
    Flag,
    Tflag,
    Target,
    Master,
    Player,
    Assi,
    Assiplay,
    Up,
    Down,
    Losebase,
    Palamlv,
    Explv,
    Ejac,
    Prevcom,
    Selectcom,
    Nextcom,
    Result,
    Count,
    A,
    B,
    C,
    Charanum,
    LastloadNo,
    LastloadVersion,
};

const QHash<QString, SysIntKey>& sysIntKeyTable()
{
    static const QHash<QString, SysIntKey> table = {
    {"DAY", SysIntKey::Day},
    {"MONEY", SysIntKey::Money},
    {"TIME", SysIntKey::Time},
    {"ITEM", SysIntKey::Item},
    {"ITEMSALES", SysIntKey::Itemsales},
    {"ITEMPRICE", SysIntKey::Itemprice},
    {"NOITEM", SysIntKey::Noitem},
    {"BOUGHT", SysIntKey::Bought},
    {"PBAND", SysIntKey::Pband},
    {"FLAG", SysIntKey::Flag},
    {"TFLAG", SysIntKey::Tflag},
    {"TARGET", SysIntKey::Target},
    {"MASTER", SysIntKey::Master},
    {"PLAYER", SysIntKey::Player},
    {"ASSI", SysIntKey::Assi},
    {"ASSIPLAY", SysIntKey::Assiplay},
    {"UP", SysIntKey::Up},
    {"DOWN", SysIntKey::Down},
    {"LOSEBASE", SysIntKey::Losebase},
    {"PALAMLV", SysIntKey::Palamlv},
    {"EXPLV", SysIntKey::Explv},
    {"EJAC", SysIntKey::Ejac},
    {"PREVCOM", SysIntKey::Prevcom},
    {"SELECTCOM", SysIntKey::Selectcom},
    {"NEXTCOM", SysIntKey::Nextcom},
    {"RESULT", SysIntKey::Result},
    {"COUNT", SysIntKey::Count},
    {"A", SysIntKey::A},
    {"B", SysIntKey::B},
    {"C", SysIntKey::C},
    {"CHARANUM", SysIntKey::Charanum},
    {"LASTLOAD_NO", SysIntKey::LastloadNo},
    {"LASTLOAD_VERSION", SysIntKey::LastloadVersion},
    };
    return table;
}

inline SysIntKey sysIntKeyOf(const QString& key)
{
    const auto& table = sysIntKeyTable();
    const auto it = table.constFind(key);
    return it == table.constEnd() ? SysIntKey::Unknown : it.value();
}
} // namespace

qint64 VariableStorage::readSystemIntKey(const QString& key, int index) const
{
    // Check for system variables and call appropriate getter
    switch (sysIntKeyOf(key)) {
    case SysIntKey::Day: return getDay(index);
    case SysIntKey::Money: return getMoney(index);
    case SysIntKey::Time: return getTime(index);
    case SysIntKey::Item: return getItem(index);
    case SysIntKey::Itemsales: return getItemsales(index);
    case SysIntKey::Itemprice: return getItemprice(index);
    case SysIntKey::Noitem: return getNoitem(index);
    case SysIntKey::Bought: return getBought(index);
    case SysIntKey::Pband: return getPband(index);
    case SysIntKey::Flag: return getFlag(index);
    case SysIntKey::Tflag: return getTflag(index);
    case SysIntKey::Target: return getTarget(index);
    case SysIntKey::Master: return getMaster(index);
    case SysIntKey::Player: return getPlayer(index);
    case SysIntKey::Assi: return getAssi(index);
    case SysIntKey::Assiplay: return getAssiplay(index);
    case SysIntKey::Up: return getUp(index);
    case SysIntKey::Down: return getDown(index);
    case SysIntKey::Losebase: return getLosebase(index);
    case SysIntKey::Palamlv: return getPalamlv(index);
    case SysIntKey::Explv: return getExplv(index);
    case SysIntKey::Ejac: return getEjac(index);
    case SysIntKey::Prevcom: return getPrevcom(index);
    case SysIntKey::Selectcom: return getSelectcom(index);
    case SysIntKey::Nextcom: return getNextcom(index);
    case SysIntKey::Result: return getResult(index);
    case SysIntKey::Count: return getCount(index);
    case SysIntKey::A: return getA(index);
    case SysIntKey::B: return getB(index);
    case SysIntKey::C: return getC(index);
    case SysIntKey::Charanum: return m_charaList.size();
    case SysIntKey::LastloadNo: case SysIntKey::LastloadVersion: return m_systemIntVars.value(key);
    case SysIntKey::Unknown: break;
    }
    // Not a system variable, return 0
    return 0;
}

void VariableStorage::setSystemVariable(const QString &name, int index, qint64 value)
{
        writeSystemIntKey(systemVariableName(name), index, value);
}

void VariableStorage::writeSystemIntKey(const QString& key, int index, qint64 value)
{
    const auto id = sysIntKeyOf(key);
    // 原链首项：LASTLOAD_* 由装载器直接写表，index!=0 时静默忽略。
    if (id == SysIntKey::LastloadNo || id == SysIntKey::LastloadVersion) {
        if (index == 0) m_systemIntVars[key] = value;
        return;
    }
    // Check for system variables and call appropriate setter
    switch (id) {
    case SysIntKey::Day: { setDay(index, value); return; }
    case SysIntKey::Money: { setMoney(index, value); return; }
    case SysIntKey::Time: { setTime(index, value); return; }
    case SysIntKey::Item: { setItem(index, value); return; }
    case SysIntKey::Itemsales: { setItemsales(index, value); return; }
    case SysIntKey::Itemprice: { setItemprice(index, value); return; }
    case SysIntKey::Noitem: { setNoitem(index, value); return; }
    case SysIntKey::Bought: { setBought(index, value); return; }
    case SysIntKey::Pband: { setPband(index, value); return; }
    case SysIntKey::Flag: { setFlag(index, value); return; }
    case SysIntKey::Tflag: { setTflag(index, value); return; }
    case SysIntKey::Target: { setTarget(index, value); return; }
    case SysIntKey::Master: { setMaster(index, value); return; }
    case SysIntKey::Player: { setPlayer(index, value); return; }
    case SysIntKey::Assi: { setAssi(index, value); return; }
    case SysIntKey::Assiplay: { setAssiplay(index, value); return; }
    case SysIntKey::Up: { setUp(index, value); return; }
    case SysIntKey::Down: { setDown(index, value); return; }
    case SysIntKey::Losebase: { setLosebase(index, value); return; }
    case SysIntKey::Palamlv: { setPalamlv(index, value); return; }
    case SysIntKey::Explv: { setExplv(index, value); return; }
    case SysIntKey::Ejac: { setEjac(index, value); return; }
    case SysIntKey::Prevcom: { setPrevcom(index, value); return; }
    case SysIntKey::Selectcom: { setSelectcom(index, value); return; }
    case SysIntKey::Nextcom: { setNextcom(index, value); return; }
    case SysIntKey::Result: { setResult(index, value); return; }
    case SysIntKey::Count: { setCount(index, value); return; }
    case SysIntKey::A: { setA(index, value); return; }
    case SysIntKey::B: { setB(index, value); return; }
    case SysIntKey::C: { setC(index, value); return; }
    // 只读项：原链里没有它们的写分支，落到函数尾即静默忽略，这里显式写成同一行为。
    case SysIntKey::Charanum: return;
    case SysIntKey::LastloadNo: case SysIntKey::LastloadVersion: return;
    case SysIntKey::Unknown: break;
    }
}

namespace {
// 存档单元的逐元素形状换算（最后一维连续，与旧的 coordinates() 一致）。
// 这两个模板只负责「按下标取一格」的循环；格子从哪来由各 Slot 分支绑定。
template <typename Cell>
void appendInts(EraBinaryData::Variable& v, Cell&& cell)
{
    const QList<int>& dims = v.dimensions;
    const int axes = dims.size();
    const int d0 = qMax(1, dims.value(0)), d1 = qMax(1, dims.value(1)), d2 = qMax(1, dims.value(2));
    const int n = erasave::shapeCount(dims);
    for (int i = 0; i < n; ++i) {
        int x = 0, y = 0, z = 0;
        if (axes <= 1) x = i % d0;               // 标量（rank 0）只有 i = 0
        else if (axes == 2) { x = (i / d1) % d0; y = i % d1; }
        else { z = i % d2; const int t = i / d2; y = t % d1; x = t / d1; }
        v.integers.append(cell(x, y, z));
    }
}
template <typename Cell>
void appendStrings(EraBinaryData::Variable& v, Cell&& cell)
{
    const QList<int>& dims = v.dimensions;
    const int axes = dims.size();
    const int d0 = qMax(1, dims.value(0)), d1 = qMax(1, dims.value(1)), d2 = qMax(1, dims.value(2));
    const int n = erasave::shapeCount(dims);
    for (int i = 0; i < n; ++i) {
        int x = 0, y = 0, z = 0;
        if (axes <= 1) x = i % d0;
        else if (axes == 2) { x = (i / d1) % d0; y = i % d1; }
        else { z = i % d2; const int t = i / d2; y = t % d1; x = t / d1; }
        v.strings.append(cell(x, y, z));
    }
}
} // namespace

// 存档映射层的存储侧：一个条目 -> 一个存档变量。
// 键一律走 storageKeyFor(VariableKey)（id -> 存储键的唯一入口），不再由
// 档案代码按名字重新解析作用域/大小写/REF。
EraBinaryData::Variable VariableStorage::readSaveEntry(const erasave::Entry& entry, int charaSlot) const
{
    EraBinaryData::Variable v;
    v.name = entry.name;
    v.string = entry.string;
    v.dimensions = entry.dimensions;
    const QString& key = storageKeyFor(entry.key);
    switch (entry.slot) {
    case erasave::Slot::SystemInt1D:
        appendInts(v, [&](int x, int, int) { return getSystemVariable(entry.name, x); });
        break;
    case erasave::Slot::GlobalInt1D:
        appendInts(v, [&](int x, int, int) { return readIntSlot(key, {x}); });
        break;
    case erasave::Slot::GlobalInt2D:
        appendInts(v, [&](int x, int y, int) { return getGlobalInt2DRaw(key, x, y); });
        break;
    case erasave::Slot::GlobalInt3D:
        appendInts(v, [&](int x, int y, int z) { return getGlobalInt3DRaw(key, x, y, z); });
        break;
    case erasave::Slot::GlobalStr1D:
        appendStrings(v, [&](int x, int, int) { return getGlobalStr1DRaw(key, x); });
        break;
    case erasave::Slot::GlobalStr2D:
        appendStrings(v, [&](int x, int y, int) { return getGlobalStr2DRaw(key, x, y); });
        break;
    case erasave::Slot::GlobalStr3D:
        appendStrings(v, [&](int x, int y, int z) { return getGlobalStr3DRaw(key, x, y, z); });
        break;
    case erasave::Slot::CharaInt1D:
        appendInts(v, [&](int x, int, int) {
            return charaSlot >= 0 ? readCharaIntSlot(key, charaSlot, {x}) : 0; });
        break;
    case erasave::Slot::CharaInt2D:
        appendInts(v, [&](int x, int y, int) {
            return charaSlot >= 0 ? readCharaIntSlot(key, charaSlot, {x, y}) : 0; });
        break;
    case erasave::Slot::CharaStr1D:
        appendStrings(v, [&](int x, int, int) {
            return charaSlot >= 0 ? readCharaStrSlot(key, charaSlot, {x}).text : QString(); });
        break;
    case erasave::Slot::CharaStr2D:
        appendStrings(v, [&](int x, int y, int) {
            return charaSlot >= 0 ? readCharaStrSlot(key, charaSlot, {x, y}).text : QString(); });
        break;
    }
    return v;
}

void VariableStorage::writeSaveEntry(const erasave::Entry& entry, int charaSlot, int x, int y, int z,
                                     qint64 number, const QString& text)
{
    const QString& key = storageKeyFor(entry.key);
    switch (entry.slot) {
    case erasave::Slot::SystemInt1D: setSystemVariable(entry.name, x, number); break;
    case erasave::Slot::GlobalInt1D: writeIntSlot(key, {x}, number, "读档写"); break;
    case erasave::Slot::GlobalStr1D: writeStrSlot(key, {x}, FlatStringValue(text), "读档写"); break;
    case erasave::Slot::GlobalInt2D: writeIntSlot(key, {x, y}, number, "读档写"); break;
    case erasave::Slot::GlobalStr2D: writeStrSlot(key, {x, y}, FlatStringValue(text), "读档写"); break;
    case erasave::Slot::GlobalInt3D: writeIntSlot(key, {x, y, z}, number, "读档写"); break;
    case erasave::Slot::GlobalStr3D: writeStrSlot(key, {x, y, z}, FlatStringValue(text), "读档写"); break;
    case erasave::Slot::CharaInt1D:
        if (charaSlot >= 0) writeCharaIntSlot(key, charaSlot, {x}, number);
        break;
    case erasave::Slot::CharaStr1D:
        if (charaSlot >= 0) writeCharaStrSlot(key, charaSlot, {x}, FlatStringValue(text));
        break;
    case erasave::Slot::CharaInt2D:
        if (charaSlot >= 0) writeCharaIntSlot(key, charaSlot, {x, y}, number);
        break;
    case erasave::Slot::CharaStr2D:
        if (charaSlot >= 0) writeCharaStrSlot(key, charaSlot, {x, y}, FlatStringValue(text));
        break;
    }
}

VariableStorage::SaveReadiness VariableStorage::saveReadiness() const {
    if (m_saveVariableTable == nullptr) return SaveReadiness::NoDeclarationTable;
    if (!m_saveVariableTable->dimensionsResolved()) return SaveReadiness::DeclarationsNotResolved;
    return SaveReadiness::Ready;
}

bool VariableStorage::checkSaveReadiness(const char* operation) const {
    switch (saveReadiness()) {
    case SaveReadiness::Ready:
        return true;
    case SaveReadiness::NoDeclarationTable:
        qWarning().noquote() << "[save]" << operation
                             << QCoreApplication::translate("LoadWarnings", "：没有接上声明表 —— 存档只含内建条目（用户 SAVEDATA 变量不会写入）");
        return false;
    case SaveReadiness::DeclarationsNotResolved:
        qWarning().noquote() << "[save]" << operation
                             << QCoreApplication::translate("LoadWarnings", "：声明尚未定稿（resolveDimensions 未跑）—— 存档形状可能按声明文本猜");
        return false;
    }
    return false;
}

EraBinaryData::Document VariableStorage::captureBinarySave(EraBinaryData::FileType type,
                                                           const QList<int>& selected) const {
    auto* self=const_cast<VariableStorage*>(this);
    const auto context=localContext(); self->setLocalContext({});
    EraBinaryData::Document document; document.type=type;
    // 存档条目表（名字 / 身份 / 容器 / 形状）由声明构建；这里不再认识键的形态。
    const erasave::Map map=erasave::Map::build(m_variableConfig,m_saveVariableTable,type);
    const erasave::Map charaMap=(type==EraBinaryData::FileType::Normal || type==EraBinaryData::FileType::Character)
        ? erasave::Map::build(m_variableConfig,m_saveVariableTable,EraBinaryData::FileType::Character)
        : erasave::Map{};
    if(type==EraBinaryData::FileType::Normal || type==EraBinaryData::FileType::Character) {
        QList<int> indexes=selected;
        if(indexes.isEmpty()) for(int i=0;i<charaNum();++i) indexes.append(i);
        for(int index : indexes) {
            if(index<0 || index>=charaNum()) continue;
            EraBinaryData::Character c;
            for(const auto& e:charaMap.entries()) {
                auto& entries = e.user ? c.userDefined : c.builtins;
                entries.append(readSaveEntry(e, index));

            }
            document.characters.append(c);
        }
    }
    if(type!=EraBinaryData::FileType::Character)
        for(const auto& e:map.entries()) document.variables.append(readSaveEntry(e,-1));
    document.extensions = ExtensionSaveAdapter::capture(*this, m_variableConfig, type);
    self->setLocalContext(context);
    return document;
}

void VariableStorage::applyBinarySave(const EraBinaryData::Document& document) {
    const bool normal=document.type==EraBinaryData::FileType::Normal;
    // GLOBAL is a separate lifetime and does not belong to a normal load.
    const auto globals=normal ? captureBinarySave(EraBinaryData::FileType::Global) : EraBinaryData::Document{};
    // Keep every GLOBAL declaration, including tokens that are deliberately not SAVEDATA.
    QSet<QString> globalKeys{QStringLiteral("GLOBAL"), QStringLiteral("GLOBALS")};
    if (m_saveVariableTable) for (const auto& d : m_saveVariableTable->declarationsRef())
        if (d.isGlobal) globalKeys.insert(d.name.toUpper());
    const auto preserve = [&](const auto& map) {
        std::decay_t<decltype(map)> kept;
        for (const auto& [key, cells] : map)
            if (globalKeys.contains(key)) kept.emplace(key, cells);
        return kept;
    };
    const auto keptInt=preserve(m_intSlots); const auto keptFloat=preserve(m_floatSlots); const auto keptStr=preserve(m_strSlots);
    if(normal) {
        resetForNewGame(); setLocalContext({});
        // 声明初值恢复 = resetForNewGame 的同一件事，走同一个批量实现
        //（旧代码在这里还有一份逐元素 setGlobal*D + coordinates() 的手写副本，
        // 400 万个元素读一次档付一次）。
        restoreDeclaredDefaults();
        applyBinarySave(globals);
        const auto restore=[](auto& map,const auto& kept) { for (const auto& [key, values] : kept) map.insert_or_assign(key, values); };
        restore(m_intSlots,keptInt); restore(m_floatSlots,keptFloat); restore(m_strSlots,keptStr);
    }
    const erasave::Map charaMap=erasave::Map::build(m_variableConfig,m_saveVariableTable,EraBinaryData::FileType::Character);
    const erasave::Map variableMap=erasave::Map::build(m_variableConfig,m_saveVariableTable,
        document.type==EraBinaryData::FileType::Global ? EraBinaryData::FileType::Global
        : document.type==EraBinaryData::FileType::Var ? EraBinaryData::FileType::Var
                                                      : EraBinaryData::FileType::Normal);
    const auto apply = [&](const EraBinaryData::Variable& v,const erasave::Entry& e,int character) {
        if(v.string!=e.string || v.dimensions.size()!=e.dimensions.size()) return;
        // 下标换算与 coordinates() 一致（最后一维连续），但不再为每个元素分配
        // QList；source 的轴序混合（v.dimensions 可能小于目标 dims，读不到的
        // 位置按 0/空串补）也一并内联。
        const QList<int>& dims=e.dimensions;
        const int axisCount=dims.size();
        // rank-0 形状（NAME/CALLNAME/NICKNAME/MASTERNAME/ISASSI/NO 的 dims 为空）：
        // 语义 = 单元素、下标全 0（shapeCount({}) 也返回 1）。
        int vstride0=1,vstride1=1;
        for(int axis=axisCount-2;axis>=0;--axis) {
            int vacc=1; for(int k=axis+1;k<axisCount;++k) vacc*=qMax(1,v.dimensions[k]);
            if(axis==0) vstride0=vacc; else vstride1=vacc;
        }
        const int d0=qMax(1,dims.value(0)), d1=qMax(1,dims.value(1)), d2=qMax(1,dims.value(2));
        const int count=axisCount==0 ? 1 : erasave::shapeCount(dims);
        const int slot=character;
        for(int i=0;i<count;++i) {
            int x=0,y=0,z=0,source=0; bool overlap=true;
            if(axisCount==0) {
                // rank-0：x=y=z=source=0（overlap 恒真）
            } else if(axisCount==1) {
                x=i%d0;
                if(x>=v.dimensions.value(0)) overlap=false;
                source=x;
            } else if(axisCount==2) {
                x=(i/d1)%d0; y=i%d1;
                if(x>=v.dimensions.value(0)) overlap=false;
                if(y>=v.dimensions.value(1)) overlap=false;
                source=x*vstride0+y;
            } else {
                z=i%d2; const int t=i/d2; y=t%d1; x=t/d1;
                if(x>=v.dimensions.value(0)) overlap=false;
                if(y>=v.dimensions.value(1)) overlap=false;
                if(z>=v.dimensions.value(2)) overlap=false;
                source=x*vstride0+y*vstride1+z;
            }
            const qint64 number=overlap ? v.integers.value(source) : 0;
            const QString text=overlap ? v.strings.value(source) : QString();
            writeSaveEntry(e,slot,x,y,z,number,text);
        }
    };
    const auto applyList = [&](const QList<EraBinaryData::Variable>& list,const erasave::Map& map,int character) {
        // 1808 容器里私有 savedata 的条目名是裸名：精确名查不到时按裸名回退到
        // 该段的行（同名多份取排序后第一条，见 Map::findLegacyName）。
        for(const auto& v:list) {
            const erasave::Entry* e=map.findByName(v.name);
            if(!e && document.legacyPrivateNames()) e=map.findLegacyName(v.name);
            if(e) apply(v,*e,character);
        }
    };
    if(document.type==EraBinaryData::FileType::Normal || document.type==EraBinaryData::FileType::Character) {
        for(const auto& c:document.characters) {
            // NO is the saved runtime slot's CSV/template number. Preserve it when
            // rebuilding the sparse runtime list; using the next dense number here
            // mixes storage keys with CSV numbers and breaks portrait dispatch.
            int slot = -1;
            for (const auto& v : c.builtins) {
                if (v.name.compare(QStringLiteral("NO"), Qt::CaseInsensitive) == 0
                    && !v.integers.isEmpty()) {
                    slot = static_cast<int>(v.integers.first());
                    break;
                }
            }
            if (slot < 0) {
                for (int n : m_charaList) slot = qMax(slot, n + 1);
                if (slot < 0) slot = m_charaList.size();
            }
            const int index=m_charaList.size();
            appendCharacterSnapshot({{slot, false}});
            // The snapshot append seeds the new instance; apply the saved cells
            // below as an overlay for this runtime index.
            for(const auto& e:charaMap.entries()) {
                EraBinaryData::Variable zero; zero.name=e.name; zero.string=e.string; zero.dimensions=e.dimensions;
                if(e.string) zero.strings.resize(erasave::shapeCount(e.dimensions));
                else zero.integers.resize(erasave::shapeCount(e.dimensions));
                apply(zero,e,index);
            }
            applyList(c.builtins,charaMap,index); applyList(c.userDefined,charaMap,index);
        }
    }
    applyList(document.variables,variableMap,-1);
}

FlatStringValue VariableStorage::getStringSlotInCurrentFrame(const QString& name, const QList<int>& indices) const {
    return getStringSlot(name, indices, m_privateScopeId);
}

FlatStringValue VariableStorage::getStringSlot(const QString& name, const QList<int>& indices,
                                               eravar::ScopeId scope) const {
    return readString(resolveCell(name, indices, scope, OperandType::Str));
}

// 键已解析的 getStringSlot（「变量分词」快路径用）：跳过 storageName，其余分派
// 与 getStringSlot 一致。**必须返回 FlatStringValue（带 markup 分片）** —— HTML
// 累积（html += HTML_BUTTON(...)）与打印模板都靠 markup，不能只回裸文本。
// 角色/系统字符串名（CSTR/SAVEDATA_TEXT…）在分词期已判 Dynamic，不进这里。
FlatStringValue VariableStorage::getStringSlotRaw(const QString& storageKey, const QList<int>& indices) const {
    // 键已解析：同一个判定链，但第 1 步跳过 storageName（不按 scope 重新解析）。
    const StrLocus locus = resolveStrLocus(storageKey, indices);
    return readStrLocus(locus, indices);
}

bool VariableStorage::setStringSlotRaw(const QString& storageKey, const QList<int>& indices,
                                       const FlatStringValue& value) {
    const StrLocus locus = resolveStrLocus(storageKey, indices);
    switch (locus.kind) {
    case StrLocusKind::NegativeIndex: return false;
    case StrLocusKind::GlobalStr:
        writeStrSlot(locus.key, indices, value, "写");
        return true;
    case StrLocusKind::LocalStr:
    case StrLocusKind::ArgStr:
    case StrLocusKind::WindowTitle:
    case StrLocusKind::SavedataText:
    case StrLocusKind::CharaStr:
        return setStringSlot(storageKey, indices, value, eravar::kGlobalScope);
    }
    return false;
}

bool VariableStorage::setStringSlotInCurrentFrame(const QString& name, const QList<int>& indices, const FlatStringValue& value) {
    return setStringSlot(name, indices, value, m_privateScopeId);
}

bool VariableStorage::setStringSlot(const QString& name, const QList<int>& indices,
                                    const FlatStringValue& value, eravar::ScopeId scope) {
    return writeString(resolveCell(name, indices, scope, OperandType::Str), value);
}

// ---------------------------------------------------------------------------
// `#DIM DYNAMIC` 私有变量：每次 CALL 重新分配（C# LogicalLine.ScopeIn/ScopeOut）
// ---------------------------------------------------------------------------
// 与 STATIC 的唯一差别在**生命周期**，不在存储形态：两者都是「存储键 -> 一条
// 扁平槽位序列」。所以这里不需要新的容器，只需要在进入/离开函数时把这条序列
// 换成声明初值 / 换回来。
void VariableStorage::installDynamicPrivateVars(const QList<VariableDecl>& decls) {
    m_dynamicPrivateVars.clear();
    m_dynamicPrivateStack.clear();
    for (const VariableDecl& decl : decls) {
        if (!decl.isDynamic || decl.isConst || decl.isReference || decl.scope != VarScope::Local) continue;
        if (decl.scopeKey.isEmpty()) continue;
        // Unfinalized callers may lack elementCount. Validate the whole shape
        // before using it, including when resolveDimensions rejected its product.
        qint64 elements = decl.elementCount;
        if ((elements <= 0 && !checkedShapeProduct(decl.lengths, elements))
            || elements > kMaxMultiDimElements) {
            QString message;
            if (std::any_of(decl.lengths.cbegin(), decl.lengths.cend(), [](int n) { return n <= 0; })) {
                message = QCoreApplication::translate("LoadWarnings", "声明尺寸未解析或非正数，拒绝分配");
            } else {
                QStringList dimensions;
                for (const int length : decl.lengths) dimensions.append(QString::number(length));
                message = QCoreApplication::translate("LoadWarnings", "声明尺寸 %1 的元素数超过上限 %2，拒绝分配")
                              .arg(dimensions.join(QStringLiteral(" × ")), QString::number(kMaxMultiDimElements));
            }
            qWarning().noquote() << QCoreApplication::translate("LoadWarnings", "[var] 动态变量") << decl.name << message;
            continue;
        }
        DynamicPrivateVar var;
        var.storageKey = eravar::makePrivateStorageKey(decl.scopeKey, decl.name);
        var.type = decl.type;
        var.length = int(elements);
        var.defaultInt = decl.defaultInt;
        var.defaultFloat = decl.defaultFloat;
        var.defaultStr = decl.defaultStr;
        m_dynamicPrivateVars[eravar::internName(decl.scopeKey)].append(var);
    }
}

void VariableStorage::enterDynamicPrivateScope(eravar::ScopeId scope) {
    const auto it = m_dynamicPrivateVars.constFind(scope);
    if (it == m_dynamicPrivateVars.constEnd()) return;
    ++m_slotRevision;
    DynamicPrivateSnapshot snapshot;
    snapshot.reserve(it.value().size());
    const auto take = [](auto& cells, const QString& key) -> DynamicPrivateValue {
        auto old = cells.find(key);
        if (old == cells.end()) return {};
        DynamicPrivateValue saved = std::move(old->second);
        cells.erase(old);
        return saved;
    };
    for (const DynamicPrivateVar& var : it.value()) {
        if (var.type == OperandType::Str) snapshot.append(take(m_strSlots, var.storageKey));
        else if (var.type == OperandType::Float) snapshot.append(take(m_floatSlots, var.storageKey));
        else snapshot.append(take(m_intSlots, var.storageKey));
        applyDeclaredDefault(var.storageKey, var.type, var.length,
                             var.defaultInt, var.defaultFloat, var.defaultStr);
    }
    m_dynamicPrivateStack[scope].append(std::move(snapshot));
}

void VariableStorage::leaveDynamicPrivateScope(eravar::ScopeId scope) {
    const auto it = m_dynamicPrivateVars.constFind(scope);
    if (it == m_dynamicPrivateVars.constEnd()) return;
    auto stackIt = m_dynamicPrivateStack.find(scope);
    if (stackIt == m_dynamicPrivateStack.end() || stackIt.value().isEmpty()) return;
    ++m_slotRevision;
    const DynamicPrivateSnapshot snapshot = stackIt.value().takeLast();
    const auto restore = [](auto& cells, const QString& key, const DynamicPrivateValue& saved) {
        using List = typename std::decay_t<decltype(cells)>::mapped_type;
        if (const auto* previous = std::get_if<List>(&saved)) cells.insert_or_assign(key, *previous);
        else cells.erase(key);
    };
    for (int i = 0; i < it.value().size(); ++i) {
        const DynamicPrivateVar& var = it.value().at(i);
        const auto& saved = snapshot.at(i);
        if (var.type == OperandType::Str) restore(m_strSlots, var.storageKey, saved);
        else if (var.type == OperandType::Float) restore(m_floatSlots, var.storageKey, saved);
        else restore(m_intSlots, var.storageKey, saved);
    }
}
