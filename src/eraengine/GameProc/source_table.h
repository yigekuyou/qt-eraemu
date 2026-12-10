/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_SOURCE_TABLE_H
#define ERAENGINE_GAMEPROC_SOURCE_TABLE_H

#include <QList>
#include <QtGlobal>

#include "ast/model/logical_line.h"   // ScriptPosition

namespace execution {

// ---------------------------------------------------------------------------
// SourceTable —— IR 之外的源位置表
//
// IR 的地址只有 NodeId（控制流图上的位置）。人读的「文件:行:列」不进 IR：
//   * 装载期：一个片段建表时按行顺序 append；「源行 <-> 节点」的换算只在这里；
//   * 报错/诊断：拿当前 CFG 位置（片段 + NodeId）查表；查不到就不带位置，
//     而不是回头去数行号；
//   * seal() 之后按源行寻址一律 qFatal —— 行号不能再变成地址。
//
// 本表与 IR 同生命周期，由 ScriptData 持有（整表 IR 一份、每个片段各一份）。
// SsaIr 不保存任何行号，也不持有本表的指针：控制流事实在 IR，源位置事实在这。
// ---------------------------------------------------------------------------
class SourceTable {
public:
	// 新片段从 beginRow 开始（同一片段只建一次表；重复 start 等于清空）。
	void start(int beginRow) {
		m_beginRow = beginRow;
		m_positions.clear();
		m_sealed = false;
	}
	void append(const ScriptPosition& position) { m_positions.append(position); }
	void seal() { m_sealed = true; }

	[[nodiscard]] bool sealed() const { return m_sealed; }
	[[nodiscard]] int size() const { return int(m_positions.size()); }
	[[nodiscard]] int beginRow() const { return m_beginRow; }
	[[nodiscard]] int endRow() const { return m_beginRow + size(); }

	[[nodiscard]] const ScriptPosition* position(int node) const {
		return node >= 0 && node < m_positions.size() ? &m_positions.at(node) : nullptr;
	}
	[[nodiscard]] int rowOf(int node) const {
		return node >= 0 && node < m_positions.size() ? m_beginRow + node : -1;
	}
	// 装载期分析专用：源行 -> 节点。IR 发布后行号不是地址。
	[[nodiscard]] int nodeAtRow(int row) const {
		if (m_sealed) {
			qFatal("SourceTable: source-row addressing is disabled after seal(); "
				   "control flow is addressed by NodeId only");
		}
		return row >= m_beginRow && row < endRow() ? row - m_beginRow : -1;
	}

private:
	int m_beginRow = 0;
	QList<ScriptPosition> m_positions;
	bool m_sealed = false;
};

} // namespace execution

#endif // ERAENGINE_GAMEPROC_SOURCE_TABLE_H