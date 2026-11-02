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
#pragma once

#include <QByteArray>
#include <QtGlobal>

// ---------------------------------------------------------------------------
// era_save_1808 —— 旧存档容器（容器版本 1808）的**格式描述**。只用于读。
//
// 1808 不是「另一套格式」：它是本移植把私有保存变量的作用域身份从「函数名」
// 改成「段身份 (脚本, 段起点行)」之前写出的同一套布局（写侧因此提到 1809）。
// 所以解码器不需要为它分叉出一整套读法；需要的只是三件格式事实，集中在这里：
//
//   1) 头部字段 —— decode() 与只读探针 EraBinaryData::headerVersion() 必须
//      共用**同一份**小端读法。两处各自按字节拼 magic/version，迟早会不一致
//      （探针说「1808 的档」，解码器说「截断」）。
//   2) EM 私家版追加的扩展段 tag（Map/Xml/DT）—— 这三类在本移植里是**按名字存放
//      的运行期对象**（MAP_* 的 mapStore、XML_* 的 docStore、DT_* 的 tableStore），
//      所以载荷是要**读进去**的，不是丢弃：形状在这里定义，解码器按形状读进
//      EraBinaryData::Document::extensions，读档时由 ExtensionSaveAdapter::restore
//      按键写回 store。
//   3) 私有 savedata 条目名的两边形态：1808 = 裸名（C# UserDefinedVariableData.Name），
//      1809 =「段身份 + 0x1F + 名字」。名字怎么落到哪一行不在这里判定，
//      归读档映射层（erasave::Map::findLegacyName）。
//
// 下面的声明与注释按**运行期解析顺序**排列，也就是 decode() 的读取顺序：
//
//   [0..7]   magic（HeaderMagic；ZipHeaderMagic = 其后是 gzip 压缩的正文）
//   [8..11]  容器版本（1808 / 1809）
//   [12..15] 扩展计数（写侧恒 0；非 0 = 不是本程序的档）
//   16        FileType
//   17..24    uniqueCode（游戏代码）
//   25..32    scriptVersion（GameBase.csv 的 バージョン）
//   33..      description（UTF-16LE + .NET 7bit 长度）
//   之后      Normal/Character：角色列表（0xFD 分隔内建/用户区段，0xFE 收尾）
//             Var/Global：变量表（0xFF 收尾）
//   之后      EM 扩展段：[tag][key][payload] ...（0xFF 收尾），仅 Normal/Global
//
// 1809 与 1808 在这张表里逐字节相同，唯一的差别是「私有条目名」和头里的版本号
// —— 版本号在解码入口分叉（1808/1809 都放行），条目名在读档映射层分叉。
// ---------------------------------------------------------------------------
namespace EraSave1808 {

// 解析顺序 2/3：唯一被接受的旧容器版本号。
inline constexpr quint32 ContainerVersion = 1808;

// 解析顺序 1：容器头 magic。**1808 与 1809 共用**（1809 只改了版本字段），
// 所以写侧写出的也是这两个值之一；名字前缀限定在本模块只是为了让 1808 的
// 格式事实有一个落点，不代表它们只属于旧档。
inline constexpr quint64 HeaderMagic = Q_UINT64_C(0x0a1a0a0d41524589);
inline constexpr quint64 ZipHeaderMagic = Q_UINT64_C(0x0a50495a41524589);

// 固定 16 字节的头。读出来之后，正文按 FileType 分支。
struct Header {
    quint64 magic = 0;
    quint32 version = 0;          // 1808 / 1809；两者都放行，其余判废
    quint32 extensionCount = 0;   // 写侧恒 0；非 0 = 不是本程序写的档
    [[nodiscard]] bool magicKnown() const noexcept {
        return magic == HeaderMagic || magic == ZipHeaderMagic;
    }
    [[nodiscard]] bool gzipped() const noexcept { return magic == ZipHeaderMagic; }
    // 「这个版本能不能读」不在这里判：可读集合是 {1808, 当前版本}，当前版本
    // 属于 EraBinaryData（写侧也用它），由 decode() 自己比。
};

// **唯一**的头部读法（小端，越界即失败）：从 bytes 的 pos 起读 16 字节，
// 成功则推进 pos，失败则 pos 不动。decode() 与 headerVersion() 都走这里。
[[nodiscard]] bool readHeader(const QByteArray& bytes, qsizetype& pos, Header& header);

// 解析顺序 4：FileType 只认 0..3。不重复声明枚举 —— 类型本体在
// EraBinaryData::FileType，这里只给「值合不合法」这一个判断。
[[nodiscard]] bool isKnownFileType(quint8 type) noexcept;

// 解析顺序 9：EM 私家版（`VariableData.SaveEMDataToStreamBinary`）的扩展段。
// 段内是 [tag][key][payload]，以 0xFF 收尾 —— 变量表后面的第一个 0xFF 之后
// 才是它，没有扩展段的档（C# 原生 / 本移植）那里第一个字节就是 0xFF。
enum class EmTag : quint8 {
    Map = 0x20,        // int32 条数，然后每对两条 string（key, value）
    Xml = 0x21,        // 一条 string（OuterXml）
    DataTable = 0x22,  // 两条 string（schema Xml, data Xml）
};
[[nodiscard]] bool isEmTag(quint8 raw) noexcept;
// payload 里有多少条 string（Map 先另读 int32 条数，再每条对两条）。
[[nodiscard]] int emPayloadStringCount(EmTag tag) noexcept;

// 段/变量表的收尾字节（与写侧同一个值）。
inline constexpr quint8 Eof = 0xff;

} // namespace EraSave1808
