#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include "era_save_1808.h"

namespace EraBinaryData {
// 存档容器版本的**唯一副本**：二进制头写入、文本起始标记里的数字都由它派生。
// 写出仍为1809：扩展段沿用1808/1809已有可读布局，不改变容器版本。
// 旧写器重存扩展仍可能丢失对象；新版读器继续接受1808和1809。
//
// 读侧**唯一**的兼容例外：1808（C# Emuera 的容器版本，也是本移植把私有作用域
// 身份从「函数名」改成「段身份 (脚本, 段起点行)」之前写出的版本）。两个版本
// 的主体编码逐字节相同 —— 唯一差别是 1808 里私有 savedata 变量的条目名是
// **裸名**（C# `UserDefinedVariableData.Name`），1809 里是「段身份 + 0x1F + 名字」。
// 因此 1808 只在 decode()/decodeText() 处放行，由 erasave::Map 的裸名回退
// 解析到正确的段（见 Map::findLegacyName）；写侧仍然只写 Version。
// 其它版本一律原子判废（目标 document 不变）。
inline constexpr quint32 Version = 1809;
// 唯一被接受的旧容器版本（见上）。名字保留 "Legacy" 前缀：只用于读。
// 数值的**唯一副本**在 era_save_1808.h（那里描述 1808 的布局），这里只是
// 给读侧的放行判断一个短名字。
inline constexpr quint32 LegacyVersion1808 = EraSave1808::ContainerVersion;
// 只读看法（不解析内容）：magic 命中时返回容器版本号，否则 0。
// 唯一用途是把「不是本程序写的档 / 不认识的旧版本档」与「字节坏了」区分开 ——
// CHKCHARADATA 要把 C# 的 EraDataState 3（版本不同）与 4（数据损坏）分开报：
// 能解码的档进快照、走 acceptsSave，解不出来的档只能靠这个探针分类。
// 头部字节规则不在这里重复一遍：与 decode() 共用 EraSave1808::readHeader()。
quint32 headerVersion(const QByteArray& bytes);
// Dimensions exclude the character index.
enum class FileType : quint8 { Normal = 0, Global = 1, Var = 2, Character = 3 };
struct Variable {
    QString name;
    bool string = false;
    QList<int> dimensions; // empty = scalar; one to three entries = rectangular array
    QList<qint64> integers;
    QList<QString> strings;
};
struct Character {
    QList<Variable> builtins;
    QList<Variable> userDefined;
};
// EM 私家版存档扩展段里的一项（C# `VariableData.SaveEMDataToStreamBinary`）：
// MAP_* / XML_* / DT_* 族在运行期是**按名字存放的对象**（fork_extension.cpp 的
// mapStore、fork_xml 的 docStore、fork_datatable 的 tableStore），所以这里如实
// 保留存档里的键与载荷，由读档侧按键写回对应 store —— 不再「跳过即丢弃」。
// payload 形状（见 era_save_1808.h 的 EmTag）：
//   Map      -> pairs（顺序即存档顺序，EM 的 Dictionary 也按插入序呈现）
//   Xml      -> strings[0] = OuterXml
//   DataTable-> strings[0] = 架构 XML（WriteXmlSchema），strings[1] = 数据 XML（WriteXml）
struct Extension {
    quint8 tag = 0;
    QString key;
    QList<QPair<QString, QString>> pairs;
    QStringList strings;
    [[nodiscard]] EraSave1808::EmTag emTag() const noexcept { return EraSave1808::EmTag(tag); }
};
struct Document {
    FileType type = FileType::Normal;
    qint64 uniqueCode = 0;
    qint64 scriptVersion = 0;
    QString description;
    // 读到的容器版本（decode/decodeText 填）。encode 恒写 Version，**不看**这个
    // 字段 —— 写侧只有一个版本。读档映射层用它决定是否按 1808 的裸名回退。
    quint32 containerVersion = Version;
    // true = 这份 document 来自 1808 容器：私有 savedata 条目名是裸名，
    // 按名回查要经 erasave::Map::findLegacyName。
    [[nodiscard]] bool legacyPrivateNames() const noexcept { return containerVersion != Version; }
    QList<Character> characters;
    QList<Variable> variables;
    // Normal/Global 的扩展段：变量 EOF 后按列表顺序写 tag/key/payload，再写 EOF。
    QList<Extension> extensions;
};
// Native EraDataStream text (normal and GLOBAL); schema selects the normal/GLOBAL container.
// 文本档的版本写在起始标记里（"__EMUERA_<Version>_STRAT__"），与二进制头同源。
bool encodeText(const Document& document, QByteArray& bytes, QString* error = nullptr);
bool decodeText(const QByteArray& bytes, const Document& schema, Document& document, QString* error = nullptr);
// Failure never changes the destination. No legacy port formats are accepted.
// Normal-save precheck: read type/game/version/description only, without parsing
// characters, variables or extensions. C# VariableEvaluator.cs:1873-1940 returns
// here; a malformed payload must still reach LoadFrom:2448 SAVE-list cleanup.
// Gzip precheck needs only the inflated metadata prefix; decode validates the footer.
// Binary and native text are accepted; failure leaves document unchanged.
bool decodeNormalHeader(const QByteArray& bytes, Document& document);
bool decode(const QByteArray& bytes, Document& document, QString* error = nullptr);
bool encode(const Document& document, QByteArray& bytes, QString* error = nullptr, bool gzip = false);
}
