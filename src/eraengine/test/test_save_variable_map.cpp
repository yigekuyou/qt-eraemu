// 存档映射层（erasave::Map）的验收测试：
//   1) **顺序确定性**：entries() 是数据决定的全序 —— 同一状态连 encode 两次
//      逐字节相同，且 == 新 golden（normal-new.bin / global-new.bin /
//      global-new.txt，md5 见下）。本测试**不**固定 QHash 种子：种子的直接
//      证据是 ctest 里的 test_save_variable_map_hashseed（QT_HASH_SEED=42）
//      与手工的 QT_HASH_SEED=1/42 双跑；
//   2) **1808 兼容读**：旧 golden（normal-old.bin / global-old.bin / global-old.txt，
//      容器版本 1808）现在可以读进来（写侧仍是 1809）；不认识的容器版本仍然
//     原子判废，诊断明确给出双方版本号并要求删除；
//   3) 私有变量（函数内 #DIM SAVEDATA）经 save -> load 往返值不变，写盘名
//      = 段身份文本 + 0x1F + 名字、可还原回 (脚本, 段起点行)，且 save -> load
//      -> save 字节逐字节相同；同名 @F 的两段不互相覆盖（3b）；
//   4) 映射表本身的内容（名字 / 身份 / 容器 / 形状）与 (slot, 大写名) 结构序。
//
// 新 golden（2026-10-22 重算）的 md5：
//   normal-new.bin  df2bbd5c8eb23bdecd6f0b8187ae1093（23886 字节；角色实例存储修复后重算：
//                   DOWNBASE/CUP/CDOWN 的长度字段 0 -> 100，且角色值按运行时实例保存）：
//                   与上版 golden 只差版本字段（1808 -> 1809）—— 本夹具没有
//                   函数私有 savedata 声明，条目名一个都没变（cmp 逐字节核对）；
//   global-new.bin  07bb540a2ab8c2e415a49dd5f4f1c9f3（98 字节）：同样只差版本字段；
//   global-new.txt  62ea7926b2aaa13ed0701db49ec5921d（205 字节）：只差起始标记
//                   里的版本号（"__EMUERA_1808_STRAT__" -> "…1809…"）。
//
// 新 golden 的再生成（维护用隐藏开关）：
//   EMUERA_SAVE_MAP_REGEN_GOLDEN=1 ctest --test-dir build -R test_save_variable_map
//   把三个新 golden 写回 fixtures/save-map/，md5 打到 stderr —— 人工核对后入库，
//   并同步更新本文件头与各断言处的注释。
#include <QCoreApplication>
#include <QByteArray>
#include <QDebug>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QtEndian>
#include "variable_storage.h"
#include "save_variable_map.h"
#include "ast/variable_table.h"
#include "ast/name_interner.h"
#include "era_binary_data.h"

namespace {

QByteArray readFile(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

void writeFile(const QString& path, const QByteArray& bytes)
{
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(bytes);
}

QByteArray md5(const QByteArray& bytes)
{
    return QCryptographicHash::hash(bytes, QCryptographicHash::Md5).toHex();
}

// golden 状态的声明表：只含广域/角色数据声明（没有函数私有 savedata），
// 新旧实现（映射表 / 旧 saveShapes）对它产出的**条目集合**完全一致。
void addGoldenDeclarations(VariableTable& table)
{
    VariableDecl d;
    d.name = "S1"; d.isSavedata = true; d.lengths = {4}; table.add(d);
    d = {}; d.name = "S2"; d.isSavedata = true; d.dimension = 2; d.lengths = {2, 3}; table.add(d);
    d = {}; d.name = "S3"; d.isSavedata = true; d.dimension = 3; d.lengths = {2, 2, 2}; table.add(d);
    d = {}; d.name = "SNAME"; d.type = OperandType::Str; d.isSavedata = true; d.lengths = {3}; table.add(d);
    d = {}; d.name = "S2NAME"; d.type = OperandType::Str; d.isSavedata = true; d.dimension = 2;
    d.lengths = {2, 2}; table.add(d);
    d = {}; d.name = "UG"; d.isSavedata = true; d.isGlobal = true; d.isGlobalSave = true;
    d.lengths = {2}; table.add(d);
    d = {}; d.name = "UC"; d.isSavedata = true; d.isCharaData = true; d.lengths = {2}; table.add(d);
    d = {}; d.name = "TEMP"; d.isSavedata = false; d.lengths = {2}; table.add(d);
}

void buildGoldenState(VariableStorage& storage, VariableTable& table)
{
    addGoldenDeclarations(table);
    storage.setSaveVariableTable(&table);
    storage.registerCharaDataVariable("UC", false, 1);
    storage.setSystemVariable("DAY", 0, 7);
    storage.setGlobalInt1DInCurrentFrame("S1", 0, 11); storage.setGlobalInt1DInCurrentFrame("S1", 3, 14);
    storage.setGlobalInt2DInCurrentFrame("S2", 1, 2, 1234567890123LL);
    storage.setGlobalInt3DInCurrentFrame("S3", 1, 1, 1, -42);
    storage.setGlobalStr1DInCurrentFrame("SNAME", 0, QString::fromUtf8("héllo界😀\t"));
    storage.setGlobalStr1DInCurrentFrame("SNAME", 2, "x");
    storage.setGlobalStr2DInCurrentFrame("S2NAME", 1, 1, "two");
    storage.setGlobalInt1DInCurrentFrame("UG", 0, 4); storage.setGlobalInt1DInCurrentFrame("UG", 1, 5);
    storage.setGlobalInt1DInCurrentFrame("GLOBAL", 0, 999); storage.setGlobalStr1DInCurrentFrame("GLOBALS", 0, "gl");
    storage.appendCharacterSnapshot({{1, false}, {0, false}});
    storage.setCharaStrRaw("NAME", 0, 0, "zero"); storage.setCharaStrRaw("NAME", 1, 0, "one");
    storage.setCharaIntRaw("ABL", 0, 0, 101); storage.setCharaIntRaw("ABL", 1, 0, 202);
    storage.setCharaInt("UC", 0, 1, 55);
    storage.setGlobalInt1DInCurrentFrame("TEMP", 0, 77);
}

QByteArray encodeNormal(VariableStorage& storage)
{
    auto doc = storage.captureBinarySave(EraBinaryData::FileType::Normal);
    doc.description = "golden"; doc.uniqueCode = 42; doc.scriptVersion = 1808;
    QByteArray bytes;
    if (!EraBinaryData::encode(doc, bytes)) return {};
    return bytes;
}

// 结构序断言的核心：一段存档字节解出来的条目，(slot, 大写名) 必须非降
//（每个名字查回它在映射表里的行；findByName 命不中 = 集合都不对，直接失败）。
bool orderNonDecreasing(const QList<EraBinaryData::Variable>& vars, const erasave::Map& map)
{
    int lastSlot = -1;
    QString lastName;
    for (const auto& v : vars) {
        const erasave::Entry* e = map.findByName(v.name);
        if (!e) return false;
        const int slot = int(e->slot);
        const QString upper = v.name.toUpper();
        if (slot < lastSlot) return false;
        if (slot == lastSlot && QString::compare(upper, lastName) < 0) return false;
        lastSlot = slot;
        lastName = upper;
    }
    return true;
}

} // namespace



[[maybe_unused]] static QString scopeKeyOfFunction(const VariableTable& vt, const QString& function) {
    for (const VariableDecl& d : vt.declarations()) {
        if (!d.scopeKey.isEmpty() && d.function.compare(function, Qt::CaseInsensitive) == 0)
            return d.scopeKey;
    }
    return QString();
}

int main(int argc, char** argv)
{
    // 注意：**不再** QHashSeed::setDeterministicGlobalSeed()。条目顺序由
    // erasave::Map::finalize() 排序保证，本进程内的哈希种子爱是什么是什么；
    // 种子无关的跨进程证据 = test_save_variable_map_hashseed（QT_HASH_SEED=42）
    // 与手工 QT_HASH_SEED=1/42 双跑（见任务报告）。
    QCoreApplication app(argc, argv);
    int failures = 0;
    const auto check = [&](bool ok, const char* label) {
        if (!ok) { qCritical() << "FAIL:" << label; ++failures; }
    };
    const QString fixtures = QStringLiteral(ERA_TEST_SOURCE_DIR) + QStringLiteral("/fixtures/save-map");

    // ---- 1) 1808 兼容读（写侧仍是 1809）----
    //
    // 读侧唯一放行的旧容器 = 1808：C# Emuera 写出的档（也是本移植把私有作用域
    // 身份改成「段身份」之前写出的档）。两个版本的主体编码逐字节相同，区别只在
    // 私有 savedata 的条目名（1808 = 裸名）—— 那部分由 Map::findLegacyName 处理。
    // 其它容器版本仍然原子判废（目标 document 不变，诊断给出双方版本号）。
    {
        EraBinaryData::Document doc;
        QString error;
        const QByteArray oldBytes = readFile(fixtures + QStringLiteral("/normal-old.bin"));
        check(!oldBytes.isEmpty(), "旧 NORMAL golden 文件在");
        check(EraBinaryData::decode(oldBytes, doc, &error), "旧 NORMAL 存档（1808）可读");
        check(doc.containerVersion == EraBinaryData::LegacyVersion1808,
              "旧 NORMAL 报告容器版本 1808");
        check(!doc.characters.isEmpty(), "旧 NORMAL 读到角色数据");

        // 不认识的版本（1810）仍然原子判废：不是兼容读，也不是「损坏」。
        QByteArray future = oldBytes;
        qToLittleEndian<quint32>(1810, future.data() + 8);
        EraBinaryData::Document untouched;
        untouched.uniqueCode = 99; untouched.description = QStringLiteral("untouched");
        error.clear();
        check(!EraBinaryData::decode(future, untouched, &error), "不认识的容器版本（1810）被拒绝");
        check(untouched.uniqueCode == 99 && doc.description != QStringLiteral("untouched"),
              "判废不写目标 document（读成功的那份也未被波及）");
        check(error.contains(QStringLiteral("版本不兼容")) && error.contains(QStringLiteral("请删除"))
              && error.contains(QStringLiteral("1810")),
              "判废文案：版本不兼容 + 版本号 + 请删除");

        EraBinaryData::Document globalDoc;
        const QByteArray oldGlobalBytes = readFile(fixtures + QStringLiteral("/global-old.bin"));
        check(!oldGlobalBytes.isEmpty() && EraBinaryData::decode(oldGlobalBytes, globalDoc)
              && globalDoc.containerVersion == EraBinaryData::LegacyVersion1808,
              "旧 GLOBAL 存档可读");

        EraBinaryData::Document textSchema; textSchema.type = EraBinaryData::FileType::Global;
        EraBinaryData::Document textDoc;
        const QByteArray oldTextBytes = readFile(fixtures + QStringLiteral("/global-old.txt"));
        check(!oldTextBytes.isEmpty() && EraBinaryData::decodeText(oldTextBytes, textSchema, textDoc)
              && textDoc.containerVersion == EraBinaryData::LegacyVersion1808,
              "旧 GLOBAL 文本档可读");
    }

    // ---- 2) 顺序确定：encode 与种子无关，== 新 golden ----
    {
        VariableStorage storage; storage.initialize(10, 10);
        VariableTable table;
        buildGoldenState(storage, table);
        const QByteArray bytes = encodeNormal(storage);
        check(!bytes.isEmpty(), "NORMAL 存档编码成功");
        check(encodeNormal(storage) == bytes, "同一状态连存两次逐字节相同");
        // 新 golden（2026-10-22 重算；变更理由见文件头）：
        //   normal-new.bin md5 17802dbf7b7f5d077df02d8ec9de79c0
        check(bytes == readFile(fixtures + QStringLiteral("/normal-new.bin")),
              "NORMAL 存档 == 新 golden");
        auto global = storage.captureBinarySave(EraBinaryData::FileType::Global);
        global.uniqueCode = 42; global.scriptVersion = 1808;
        QByteArray globalBytes;
        check(EraBinaryData::encode(global, globalBytes), "GLOBAL 编码成功");
        //   global-new.bin md5 07bb540a2ab8c2e415a49dd5f4f1c9f3
        check(globalBytes == readFile(fixtures + QStringLiteral("/global-new.bin")),
              "GLOBAL 存档 == 新 golden");
        QByteArray globalText;
        check(EraBinaryData::encodeText(global, globalText), "GLOBAL 文本编码成功");
        //   global-new.txt md5 62ea7926b2aaa13ed0701db49ec5921d（只差起始标记里的
        //   版本号：GLOBAL 档仅一个用户条目 UG，顺序不变）
        check(globalText == readFile(fixtures + QStringLiteral("/global-new.txt")),
              "GLOBAL 文本档 == 新 golden");

        // 结构序：解码自己刚 encode 的字节，条目 序非降。
        EraBinaryData::Document doc;
        check(EraBinaryData::decode(bytes, doc), "新 NORMAL 存档可解码");
        const erasave::Map map = erasave::Map::build(
            storage.variableConfig(), &table, EraBinaryData::FileType::Normal);
        check(orderNonDecreasing(doc.variables, map), "解码字节：variables (slot, 大写名) 序非降");
        check(doc.characters.size() == 2, "解码字节：两个角色");
        if (doc.characters.size() == 2) {
            for (const auto& c : doc.characters) {
                const erasave::Map charaMap = erasave::Map::build(
                    storage.variableConfig(), &table, EraBinaryData::FileType::Character);
                check(orderNonDecreasing(c.builtins, charaMap), "解码字节：角色内建行序非降");
                check(orderNonDecreasing(c.userDefined, charaMap), "解码字节：角色用户行序非降");
            }
        }
        EraBinaryData::Document globalDoc;
        check(EraBinaryData::decode(globalBytes, globalDoc), "新 GLOBAL 存档可解码");
        const erasave::Map globalMap = erasave::Map::build(
            storage.variableConfig(), &table, EraBinaryData::FileType::Global);
        check(orderNonDecreasing(globalDoc.variables, globalMap), "解码字节：GLOBAL 行序非降");

        // 维护用隐藏开关：把新 golden 写回 fixtures 并打印 md5（人工核对后入库）。
        if (qEnvironmentVariableIsSet("EMUERA_SAVE_MAP_REGEN_GOLDEN")) {
            writeFile(fixtures + QStringLiteral("/normal-new.bin"), bytes);
            writeFile(fixtures + QStringLiteral("/global-new.bin"), globalBytes);
            writeFile(fixtures + QStringLiteral("/global-new.txt"), globalText);
            qWarning().noquote() << "GOLDEN normal-new.bin" << md5(bytes).constData()
                                 << bytes.size();
            qWarning().noquote() << "GOLDEN global-new.bin" << md5(globalBytes).constData()
                                 << globalBytes.size();
            qWarning().noquote() << "GOLDEN global-new.bin" << md5(globalBytes).constData();
            qWarning().noquote() << "GOLDEN global-new.txt" << md5(globalText).constData()
                                 << globalText.size();
        }
    }

    // ---- 3) 私有变量：身份 = 段身份，写盘名可还原，save -> load 值不变 ----
    {
        VariableStorage storage; storage.initialize(10, 10);
        VariableTable table;
        // 私有域的唯一键 = 段身份 (脚本, 段起点行) 的文本。
        const QString funcScope = eravar::segmentKeyText(QStringLiteral("FUNC.ERB"), 0);
        VariableDecl priv;
        priv.name = "PRIV"; priv.scope = VarScope::Local; priv.function = "FUNC";
        priv.scopeKey = funcScope;
        priv.isPrivate = true; priv.isSavedata = true; priv.lengths = {3};
        priv.defaultInt = {1, 2, 3};
        table.add(priv);
        VariableDecl transient;
        transient.name = "STATIC"; transient.scope = VarScope::Local; transient.function = "FUNC";
        transient.scopeKey = funcScope;
        transient.isPrivate = true; transient.isSavedata = false; transient.lengths = {2};
        table.add(transient);
        storage.setSaveVariableTable(&table);
        storage.setPrivateScope(eravar::internName(funcScope), {QStringLiteral("PRIV"), QStringLiteral("STATIC")});
        storage.setGlobalInt1DInCurrentFrame("PRIV", 1, 4242);
        storage.setGlobalInt1DInCurrentFrame("STATIC", 0, 99);
        storage.setLocalContext({});

        // 期望值不抄字面量：与写侧同一个构造点算出。
        const QString writeName = eravar::makePrivateStorageKey(funcScope, QStringLiteral("PRIV"));
        const erasave::Map map = erasave::Map::build(
            storage.variableConfig(), &table, EraBinaryData::FileType::Normal);
        const auto* entry = map.findByKey(
            eravar::VariableKey{eravar::internName(funcScope), eravar::internName("PRIV")});
        check(entry != nullptr && entry->name == writeName, "映射表：私有 savedata 行带段身份");
        // 写盘名 = 段身份文本 + 0x1F + 名字；拆开后能还原回 (脚本, 段起点行)。
        {
            QString scopeText, nameText, script;
            int line = -2;
            eravar::splitPrivateStorageKey(writeName, scopeText, nameText);
            check(nameText == QStringLiteral("PRIV") && eravar::parseSegmentKey(scopeText, script, line)
                  && script == QStringLiteral("FUNC.ERB") && line == 0,
                  "私有写盘名可还原回 (脚本, 段起点行)");
        }
        check(map.findByKey(eravar::VariableKey{eravar::internName(funcScope),
                                                eravar::internName("STATIC")}) == nullptr,
              "映射表：非 savedata 私有变量不入表");

        auto doc = storage.captureBinarySave(EraBinaryData::FileType::Normal);
        QByteArray bytes;
        check(EraBinaryData::encode(doc, bytes), "含私有条目的存档编码成功");
        EraBinaryData::Document decoded;
        check(EraBinaryData::decode(bytes, decoded), "含私有条目的存档解码成功");
        bool wrotePrivate = false, wroteBareName = false;
        for (const auto& v : decoded.variables) {
            wrotePrivate |= v.name == writeName;
            wroteBareName |= v.name == QStringLiteral("PRIV");
        }
        check(wrotePrivate, "私有 savedata 变量写进了存档");
        check(!wroteBareName, "私有变量不再以裸名写盘（不会与别的段撞名）");

        VariableStorage restored; restored.initialize(10, 10);
        VariableTable restoredTable;
        restoredTable.add(priv);
        restored.setSaveVariableTable(&restoredTable);
        restored.applyBinarySave(decoded);
        restored.setPrivateScope(eravar::internName(funcScope), {QStringLiteral("PRIV")});
        check(restored.getGlobalInt1DInCurrentFrame("PRIV", 1) == 4242, "私有变量经 save -> load 值不变");
        check(restored.getGlobalInt1DInCurrentFrame("PRIV", 0) == 0 && restored.getGlobalInt1DInCurrentFrame("PRIV", 2) == 0,
              "私有变量的其余元素按存档值恢复");
        restored.setLocalContext({});
        // save -> load -> save：同一进程内字节逐字节相同（顺序 / 条目名 / 值都不漂移）。
        auto againDoc = restored.captureBinarySave(EraBinaryData::FileType::Normal);
        QByteArray again;
        check(EraBinaryData::encode(againDoc, again), "回读后再存成功");
        check(again == bytes, "私有条目：save -> load -> save 字节逐字节相同");
    }

    // ---- 3c) 1808 兼容读：私有 savedata 的裸名落回正确的段 ----
    {
        // 1808 容器里私有 savedata 的条目名是裸名（C# UserDefinedVariableData.Name），
        // 没有段身份。读侧按 document.legacyPrivateNames() 走 Map::findLegacyName
        // 回退，把裸名解析到该段那一行。
        const QString funcScope = eravar::segmentKeyText(QStringLiteral("LEGACY.ERB"), 0);
        VariableDecl priv;
        priv.name = "OLDPRIV"; priv.scope = VarScope::Local; priv.function = "F";
        priv.scopeKey = funcScope; priv.isPrivate = true; priv.isSavedata = true;
        priv.lengths = {2};

        VariableStorage storage; storage.initialize(10, 10);
        VariableTable table; table.add(priv);
        storage.setSaveVariableTable(&table);
        storage.setPrivateScope(eravar::internName(funcScope), {QStringLiteral("OLDPRIV")});
        storage.setGlobalInt1DInCurrentFrame("OLDPRIV", 0, 777);
        storage.setLocalContext({});

        // 照 1808 的样子写：条目名改回裸名 + 头里的容器版本字段改成 1808。
        auto legacy = storage.captureBinarySave(EraBinaryData::FileType::Normal);
        for (auto& v : legacy.variables) {
            QString scopeText, bareName;
            eravar::splitPrivateStorageKey(v.name, scopeText, bareName);
            if (!scopeText.isEmpty()) v.name = bareName;
        }
        QByteArray bytes;
        check(EraBinaryData::encode(legacy, bytes), "1808 样式存档编码成功");
        qToLittleEndian<quint32>(EraBinaryData::LegacyVersion1808, bytes.data() + 8);

        EraBinaryData::Document decoded;
        check(EraBinaryData::decode(bytes, decoded), "1808 样式存档可解码");
        check(decoded.legacyPrivateNames(), "解码结果标记为 1808（裸名）");
        bool bareEntry = false;
        for (const auto& v : decoded.variables) bareEntry |= v.name == QStringLiteral("OLDPRIV");
        check(bareEntry, "存档里的私有条目就是裸名");

        VariableStorage restored; restored.initialize(10, 10);
        VariableTable restoredTable; restoredTable.add(priv);
        restored.setSaveVariableTable(&restoredTable);
        restored.applyBinarySave(decoded);
        restored.setPrivateScope(eravar::internName(funcScope), {QStringLiteral("OLDPRIV")});
        check(restored.getGlobalInt1DInCurrentFrame("OLDPRIV", 0) == 777,
              "1808 裸名条目落回正确的段");
        restored.setLocalContext({});

        // 同一条目若装在 1809 容器里，**不**做裸名回退（写侧从不写裸名，出现裸名
        // 只可能是旧格式 —— 回退开关只跟 containerVersion 绑定）。
        EraBinaryData::Document modern = decoded;
        modern.containerVersion = EraBinaryData::Version;
        VariableStorage strict; strict.initialize(10, 10);
        VariableTable strictTable; strictTable.add(priv);
        strict.setSaveVariableTable(&strictTable);
        strict.applyBinarySave(modern);
        strict.setPrivateScope(eravar::internName(funcScope), {QStringLiteral("OLDPRIV")});
        check(strict.getGlobalInt1DInCurrentFrame("OLDPRIV", 0) == 0,
              "1809 容器里的裸名不被回退解析");
        strict.setLocalContext({});
    }

    // ---- 3b) 同名 @F 的两段：同名私有变量互不覆盖（本次改造的核心收益）----
    {
        // 同一脚本里有两个同名 @F（段起点行不同），各声明 `#DIM SAVEDATA DUP, 2`。
        // 旧身份（函数名）下二者是同一个变量；段身份下是两行、两个存储槽、
        // 两个不同的写盘名。
        const QString scopeA = eravar::segmentKeyText(QStringLiteral("DUP.ERB"), 0);
        const QString scopeB = eravar::segmentKeyText(QStringLiteral("DUP.ERB"), 9);
        VariableTable table;
        VariableDecl dup;
        dup.name = "DUP"; dup.scope = VarScope::Local; dup.function = "F";
        dup.scopeKey = scopeA; dup.isPrivate = true; dup.isSavedata = true; dup.lengths = {2};
        table.add(dup);
        dup.scopeKey = scopeB;
        table.add(dup);

        VariableStorage storage; storage.initialize(10, 10);
        storage.setSaveVariableTable(&table);
        storage.setPrivateScope(eravar::internName(scopeA), {QStringLiteral("DUP")});
        storage.setGlobalInt1DInCurrentFrame("DUP", 0, 111);
        storage.setPrivateScope(eravar::internName(scopeB), {QStringLiteral("DUP")});
        storage.setGlobalInt1DInCurrentFrame("DUP", 0, 222);
        storage.setLocalContext({});

        const QString nameA = eravar::makePrivateStorageKey(scopeA, QStringLiteral("DUP"));
        const QString nameB = eravar::makePrivateStorageKey(scopeB, QStringLiteral("DUP"));
        check(nameA != nameB, "同名 @F 两段：同名私有变量的写盘名不同");
        const erasave::Map map = erasave::Map::build(
            storage.variableConfig(), &table, EraBinaryData::FileType::Normal);
        const auto* entryA = map.findByKey(
            eravar::VariableKey{eravar::internName(scopeA), eravar::internName("DUP")});
        const auto* entryB = map.findByKey(
            eravar::VariableKey{eravar::internName(scopeB), eravar::internName("DUP")});
        check(entryA && entryB && entryA->name == nameA && entryB->name == nameB,
              "同名 @F 两段：映射表两行各持自己的段身份");

        const QByteArray bytes = [&] {
            QByteArray out;
            check(EraBinaryData::encode(storage.captureBinarySave(EraBinaryData::FileType::Normal), out),
                  "同名 @F 两段：存档编码成功");
            return out;
        }();
        EraBinaryData::Document decoded;
        check(EraBinaryData::decode(bytes, decoded), "同名 @F 两段：存档可解码");
        int foundA = 0, foundB = 0;
        for (const auto& v : decoded.variables) {
            if (v.name == nameA) { ++foundA; check(v.integers.value(0) == 111, "同名 @F 两段：段 A 值 111"); }
            if (v.name == nameB) { ++foundB; check(v.integers.value(0) == 222, "同名 @F 两段：段 B 值 222"); }
        }
        check(foundA == 1 && foundB == 1, "同名 @F 两段：存档里两条互不覆盖");

        VariableStorage restored; restored.initialize(10, 10);
        VariableTable restoredTable;
        dup.scopeKey = scopeA; restoredTable.add(dup);
        dup.scopeKey = scopeB; restoredTable.add(dup);
        restored.setSaveVariableTable(&restoredTable);
        restored.applyBinarySave(decoded);
        restored.setPrivateScope(eravar::internName(scopeA), {QStringLiteral("DUP")});
        const qint64 valueA = restored.getGlobalInt1DInCurrentFrame("DUP", 0);
        restored.setPrivateScope(eravar::internName(scopeB), {QStringLiteral("DUP")});
        const qint64 valueB = restored.getGlobalInt1DInCurrentFrame("DUP", 0);
        restored.setLocalContext({});
        check(valueA == 111 && valueB == 222, "同名 @F 两段：读档后各段值互不覆盖");

        QByteArray again;
        check(EraBinaryData::encode(restored.captureBinarySave(EraBinaryData::FileType::Normal), again),
              "同名 @F 两段：回读后再存成功");
        check(again == bytes, "同名 @F 两段：save -> load -> save 字节逐字节相同");
    }

    // AUDIT #5: public declaration and capture/apply round trip, without a loader.
    {
        VariableTable table;
        VariableDecl d;
        d.name = "DAY"; d.isSavedata = true; d.lengths = {1}; d.elementCount = 1;
        check(table.addChecked(d) == VariableTable::DeclStatus::BuiltinSavedataConflict,
              "savedataBuiltinCollisionRoundTrip: DAY rejected with typed conflict");
        VariableStorage storage;
        storage.setSaveVariableTable(&table);
        storage.setSystemVariable("DAY", 0, 123);
        const auto saved = storage.captureBinarySave(EraBinaryData::FileType::Normal);
        int count = 0;
        for (const auto& v : saved.variables) if (v.name == "DAY") ++count;
        check(count == 1, "savedataBuiltinCollisionRoundTrip: exactly one DAY entry");
        storage.setSystemVariable("DAY", 0, 456);
        storage.applyBinarySave(saved);
        check(storage.getSystemVariable("DAY", 0) == 123,
              "savedataBuiltinCollisionRoundTrip: loaded DAY=123");
        d.name = "day";
        check(!table.add(d), "savedataBuiltinCollisionRoundTrip: case insensitive rejection");
        d.name = "USER_DAY";
        check(table.add(d), "savedataBuiltinCollisionRoundTrip: ordinary SAVEDATA remains valid");
        d.name = "DAY"; d.scope = VarScope::Local;
        d.scopeKey = eravar::segmentKeyText(QStringLiteral("PRIVATE.ERB"), 0);
        check(table.add(d), "savedataBuiltinCollisionRoundTrip: private scope has distinct identity");
        const auto map = erasave::Map::build(VariableConfig{}, &table, EraBinaryData::FileType::Normal);
        const auto* builtin = map.findByName(QStringLiteral("DAY"));
        const auto* local = map.findByName(eravar::makePrivateStorageKey(d.scopeKey, d.name));
        check(builtin && !builtin->user && local && local->user && builtin->key != local->key,
              "savedataBuiltinCollisionRoundTrip: scoped DAY cannot shadow builtin save identity");
        d.scope = VarScope::Global; d.scopeKey.clear(); d.isSavedata = false;
        check(table.add(d), "savedataBuiltinCollisionRoundTrip: non-SAVEDATA declaration unchanged");
    }

    // ---- 4) 映射表本身：名字 -> 容器/形状是数据；条目结构序 ----
    {
        VariableTable table;
        VariableDecl d;
        d.name = "S2"; d.isSavedata = true; d.dimension = 2; d.lengths = {2, 3}; table.add(d);
        d = {}; d.name = "SNAME"; d.type = OperandType::Str; d.isSavedata = true;
        d.lengths = {3}; table.add(d);
        d = {}; d.name = "UC"; d.isSavedata = true; d.isCharaData = true; d.lengths = {2}; table.add(d);
        VariableConfig config;
        const erasave::Map normal = erasave::Map::build(config, &table, EraBinaryData::FileType::Normal);
        const auto* s2 = normal.findByName("S2");
        check(s2 && s2->slot == erasave::Slot::GlobalInt2D && s2->dimensions == QList<int>({2, 3}) && !s2->string,
              "映射表：2D 整型声明 -> GlobalInt2D");
        const auto* sname = normal.findByName("SNAME");
        check(sname && sname->slot == erasave::Slot::GlobalStr1D && sname->string,
              "映射表：1D 字符串声明 -> GlobalStr1D");
        const auto* day = normal.findByName("DAY");
        check(day && day->slot == erasave::Slot::SystemInt1D, "映射表：系统 1D 整型 -> SystemInt1D");
        const auto* random = normal.findByName("RANDDATA");
        check(random && random->slot == erasave::Slot::GlobalInt1D,
              "映射表：RANDDATA 无系统槽 -> GlobalInt1D");
        check(normal.findByName("GLOBAL") == nullptr, "映射表：普通存档不含 GLOBAL 条目");
        const erasave::Map globals = erasave::Map::build(config, &table, EraBinaryData::FileType::Global);
        const auto* g = globals.findByName("GLOBAL");
        check(g && g->slot == erasave::Slot::GlobalInt1D, "映射表：GLOBAL 条目在 GLOBAL 档");
        const erasave::Map chars = erasave::Map::build(config, &table, EraBinaryData::FileType::Character);
        const auto* name = chars.findByName("NAME");
        check(name && name->slot == erasave::Slot::CharaStr1D && name->dimensions.isEmpty(),
              "映射表：角色 NAME 是 rank-0 字符串");
        const auto* cflag = chars.findByName("CDFLAG");
        check(cflag && cflag->slot == erasave::Slot::CharaInt2D, "映射表：角色 CFLAG 是 2D 整型");
        const auto* uc = chars.findByName("UC");
        check(uc && uc->slot == erasave::Slot::CharaInt1D && uc->user, "映射表：用户 CHARADATA 进角色段");
        const auto* temp = normal.findByName("TEMP");
        check(temp == nullptr, "映射表：非 SAVEDATA 声明不进表");
        const erasave::Map var = erasave::Map::build(config, &table, EraBinaryData::FileType::Var);
        check(var.findByName("GLOBAL") && var.findByName("S2"), "映射表：SAVEVAR 档 = 普通 + GLOBAL");
        // shapeCount 与旧实现的越界保护一致
        check(erasave::shapeCount({2, 3}) == 6 && erasave::shapeCount({}) == 1
              && erasave::shapeCount({-1}) == 0 && erasave::shapeCount({20000000, 2}) == 0,
              "shapeCount：尺寸与越界");

        // 排序契约（正向）：entries() 的 (slot, 大写名) 序非降。
        const auto orderOk = [](const erasave::Map& m) {
            int lastSlot = -1; QString lastName;
            for (const auto& e : m.entries()) {
                const QString upper = e.name.toUpper();
                if (int(e.slot) < lastSlot) return false;
                if (int(e.slot) == lastSlot && QString::compare(upper, lastName) < 0) return false;
                lastSlot = int(e.slot); lastName = upper;
            }
            return true;
        };
        check(orderOk(normal), "映射表：NORMAL 条目 序非降");
        check(orderOk(globals) && orderOk(chars) && orderOk(var),
              "映射表：GLOBAL/CHARACTER/VAR 条目 序非降");
        // 排序契约（反向）：同一组声明换个插入序 add（m_globals 的 QHash 内部
        // 布局随之不同），排出的全序必须一致 —— 顺序不可能来自任何遍历序。
        {
            VariableTable shuffled;
            VariableDecl d2;
            d2.name = "UC"; d2.isSavedata = true; d2.isCharaData = true; d2.lengths = {2};
            shuffled.add(d2);
            d2 = {}; d2.name = "SNAME"; d2.type = OperandType::Str; d2.isSavedata = true;
            d2.lengths = {3}; shuffled.add(d2);
            d2 = {}; d2.name = "S2"; d2.isSavedata = true; d2.dimension = 2;
            d2.lengths = {2, 3}; shuffled.add(d2);
            const erasave::Map normalShuffled =
                erasave::Map::build(config, &shuffled, EraBinaryData::FileType::Normal);
            bool same = normalShuffled.entries().size() == normal.entries().size();
            for (int i = 0; same && i < normal.entries().size(); ++i)
                same = normal.entries().at(i).name == normalShuffled.entries().at(i).name
                    && normal.entries().at(i).slot == normalShuffled.entries().at(i).slot;
            check(same, "映射表：声明插入序不同，entries() 全序相同");
        }

        // AUDIT #5：旧断言要求同名并存且用户索引胜出，锁定的是丢值缺陷。
        // 声明期拒绝该歧义，内建 SAVESTR 的文件身份保持唯一。
        {
            VariableTable clash;
            VariableDecl c; c.name = "SAVESTR"; c.isSavedata = true; c.lengths = {3};
            check(clash.addChecked(c) == VariableTable::DeclStatus::BuiltinSavedataConflict,
                  "映射表：拒绝与内建 SAVESTR 同名的全局 SAVEDATA");
            const erasave::Map clashMap = erasave::Map::build(
                config, &clash, EraBinaryData::FileType::Normal);
            bool hasBuiltinRow = false;
            for (const auto& e : clashMap.entries())
                if (e.name == QStringLiteral("SAVESTR") && !e.user) { hasBuiltinRow = true; break; }
            check(hasBuiltinRow, "映射表：内建 SAVESTR 行仍在");
            const erasave::Entry* hit = clashMap.findByName(QStringLiteral("SAVESTR"));
            check(hit != nullptr, "映射表：重打内建名后 findByName 命中");
            check(hit && !hit->user && hit->slot == erasave::Slot::GlobalStr1D,
                  "映射表：SAVESTR 唯一映射到内建字符串槽");
        }
    }

    qInfo() << "save variable map failures:" << failures;
    return failures ? 1 : 0;
}
