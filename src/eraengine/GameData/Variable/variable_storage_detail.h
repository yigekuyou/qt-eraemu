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

// VariableStorage 的**私有工具**：只属于 GameData/Variable/ 下的实现文件，
// 不对外暴露（引擎其余部分通过 variable_storage.h 的成员访问）。
//
// 出现在这里的原因只有一个：variable_storage.cpp 按关注点拆成多个 .cpp 之后，
// 这几条形状校验 / 名字判定要被其中多个文件共用，复制一份就是两份事实。

#include <QList>
#include <QSet>
#include <QString>
#include <limits>

#include "save_variable_map.h"

namespace eravar::detail {

// 「存储只有一条扁平串序列」的系统字符串数组名（大写）。见 resolveVariableAccess。
inline bool isPlainSystemStringArray(const QString& upper)
{
    static const QSet<QString> names = {
        QStringLiteral("GLOBALS"), QStringLiteral("STR"),
        QStringLiteral("TSTR"), QStringLiteral("SAVESTR")
    };
    return names.contains(upper);
}

// 形状 -> 元素数。元素总数按 erasave::kMaxVariableElements 封顶（与声明预算同一口径）。
inline bool checkedShapeProduct(const QList<int>& lengths, qint64& product)
{
    product = 1;
    for (const int length : lengths) {
        if (length <= 0 || product > erasave::kMaxVariableElements / length)
            return false;
        product *= length;
    }
    return true;
}

// 行主序的步长（最后一维连续），按元素预算与 int 步长两个上限校验。
inline bool checkedShapeStrides(const QList<int>& lengths, QList<int>& strides)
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

} // namespace eravar::detail