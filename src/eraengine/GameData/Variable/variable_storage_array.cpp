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

// 一维数组指令的元素读写，以及存档单元的逐元素形状换算。

#include "variable_storage.h"

#include "Extension/extension_save_adapter.h"
#include "GameData/era_binary_data.h"
#include "variable_storage_detail.h"

#include <QCoreApplication>
#include <QSet>

#include <limits>

using eravar::detail::checkedShapeProduct;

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
