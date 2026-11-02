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
#include "era_save_1808.h"

#include <QtEndian>

namespace EraSave1808 {

bool readHeader(const QByteArray& bytes, qsizetype& pos, Header& header)
{
    // 越界就整体失败，不动 pos：探针拿半个头去猜版本，比说「不知道」更糟。
    if (pos < 0 || pos > bytes.size() || bytes.size() - pos < 16) return false;
    const char* p = bytes.constData() + pos;
    header.magic = qFromLittleEndian<quint64>(p);
    header.version = qFromLittleEndian<quint32>(p + 8);
    header.extensionCount = qFromLittleEndian<quint32>(p + 12);
    pos += 16;
    return true;
}

bool isKnownFileType(quint8 type) noexcept
{
    return type <= quint8(3);   // Normal / Global / Var / Character
}

bool isEmTag(quint8 raw) noexcept
{
    return raw == quint8(EmTag::Map) || raw == quint8(EmTag::Xml) || raw == quint8(EmTag::DataTable);
}

int emPayloadStringCount(EmTag tag) noexcept
{
    switch (tag) {
    case EmTag::Map: return 0;          // 前导 int32 条数，然后每对两条，见调用方
    case EmTag::Xml: return 1;          // OuterXml
    case EmTag::DataTable: return 2;    // schema Xml + data Xml
    }
    return 0;
}

} // namespace EraSave1808
