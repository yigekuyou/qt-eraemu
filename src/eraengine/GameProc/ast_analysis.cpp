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
#include "ast_analysis.h"

#include <algorithm>

namespace astanalysis {

void Input::forEachScript(const std::function<void(const QString&, const ScriptData&)>& visit) const {
    auto names = scripts.keys();
    std::sort(names.begin(), names.end());
    for (const auto& name : names) {
        visit(name, scripts.constFind(name).value());
    }
}

Results Pipeline::run(const Input& input) const {
    Results results;
    for (const auto& pass : m_passes) pass(input, results);
    return results;
}

}  // namespace astanalysis
