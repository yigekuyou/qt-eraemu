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

// LOCAL / ARG 帧、系统变量、全局 1D–3D 与显式作用域的按名访问。

#include "variable_storage.h"
#include "ast/tables/system_variables.h"

#include <QCoreApplication>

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

// ================= 全局整型 / 字符串 1D/2D/3D =================
// 三种维数、名字访问与 Raw 访问都是同一对原语（readIntSlot / writeIntSlot、
// readStrSlot / writeStrSlot）的薄包装：维数只体现在 indices 的个数上。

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
