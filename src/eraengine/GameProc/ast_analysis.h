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
#ifndef ERAENGINE_GAMEPROC_AST_ANALYSIS_H
#define ERAENGINE_GAMEPROC_AST_ANALYSIS_H

#include "script_data.h"
#include "ast/model/user_function.h"

#include <any>
#include <functional>
#include <initializer_list>
#include <utility>
#include <vector>

class EraParseTable;
class VariableTable;
class VariableConfig;
class VariableStorage;

namespace astanalysis {

// Borrowed view of all installed scripts. Custom passes see pre-binding ASTs.
// Built-in analysis sees the ASTs after binding and validation.
// The function map contains the current winners.
struct Input {
	const QHash<QString, ScriptData>& scripts;
	const VariableTable& variables;
	const QHash<QString, UserFunctionDecl>& functions;
	const VariableConfig* variableConfig = nullptr;
	QString directEntry = {}; // optional host entry selected before analysis
	const VariableStorage* variableStorage = nullptr; // effective extents of fixed system arrays

	// Visit script names in lexical order, then read lines in their stored order.
	void forEachScript(const std::function<void(const QString&, const ScriptData&)>& visit) const;
};

// One value per analysis-specific type. Publish owned facts (e.g. script name
// and line index) that survive the legacy passes updating the AST in place.
class Results {
public:
	template<class T>
	[[nodiscard]] T take() {
		for (auto& value : m_values) {
			if (auto* fact = std::any_cast<T>(&value)) return std::move(*fact);
		}
		return {};
	}

	template<class T>
	[[nodiscard]] const T* find() const {
		for (const auto& value : m_values) {
			if (const auto* fact = std::any_cast<T>(&value)) return fact;
		}
		return nullptr;
	}

	template<class T>
	void set(T value) {
		for (auto& entry : m_values) {
			if (std::any_cast<T>(&entry)) {
				entry.emplace<T>(std::move(value));
				return;
			}
		}
		m_values.emplace_back(std::in_place_type<T>, std::move(value));
	}

private:
	std::vector<std::any> m_values;
};

// Passes treat Input and everything it refers to as read-only. Earlier passes
// publish facts that later passes can query by type in the same run.
using Pass = std::reference_wrapper<void(const Input&, Results&)>;

class Pipeline {
public:
	Pipeline() = default;
	Pipeline(std::initializer_list<Pass> passes) : m_passes(passes) {}

	[[nodiscard]] Results run(const Input& input) const;

private:
	friend class ::EraParseTable;
	// Load-only driver: custom passes, diagnostics, AST optimization, IR and analysis.
	void runLoad(EraParseTable& table, bool backgroundIr, bool releaseAst) const;

	std::vector<Pass> m_passes;
};

}  // namespace astanalysis

#endif  // ERAENGINE_GAMEPROC_AST_ANALYSIS_H
