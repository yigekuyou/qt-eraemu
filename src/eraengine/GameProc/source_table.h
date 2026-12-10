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
		requireLoading();
		return row >= m_beginRow && row < endRow() ? row - m_beginRow : -1;
	}
	// 装载期：紧跟在 row 之后的那一行的节点（-1 = 越界）。
	//
	// 降级器读的是「跳转标记」（它按源行记事实），要落到节点上就得做
	// 「行的下一条」。以前这句话写成 at(row + 1)，散在 ssa_ir.cpp 里；
	// 现在它只在本表内部存在 —— 表是唯一知道「行与节点怎么对应」的地方。
	[[nodiscard]] int nodeAfterRow(int row) const { return nodeAtRow(row + 1); }
	// 装载期：紧挨在 row 之前的那一行的节点。跳转标记给的是「结构收尾行之后」，
	// 收尾行本身要靠这个查回来（同样只在本表里做减法）。
	[[nodiscard]] int nodeBeforeRow(int row) const { return nodeAtRow(row - 1); }

private:
	void requireLoading() const {
		if (m_sealed) {
			qFatal("SourceTable: source-row addressing is disabled after seal(); "
				   "control flow is addressed by NodeId only");
		}
	}

	int m_beginRow = 0;
	QList<ScriptPosition> m_positions;
	bool m_sealed = false;
};

} // namespace execution

#endif // ERAENGINE_GAMEPROC_SOURCE_TABLE_H