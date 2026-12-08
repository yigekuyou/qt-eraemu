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

// RESETDATA / 新开游戏、CSV 模板快照，以及角色数据变量的登记。

#include "variable_storage.h"

#include "Extension/extension_save_adapter.h"

#include <QDebug>

#include <cstring>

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
