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

// 角色变量（CHARADATA 读写）与角色列表（ADDCHARA / DELCHARA / CHARANUM …）。

#include "variable_storage.h"

#include "Extension/extension_save_adapter.h"

#include <QDebug>
#include <QSet>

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
