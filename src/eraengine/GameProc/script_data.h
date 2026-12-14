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
#ifndef ERAENGINE_GAMEPROC_SCRIPT_DATA_H
#define ERAENGINE_GAMEPROC_SCRIPT_DATA_H

#include <QFuture>
#include <QHash>
#include <QList>
#include <QMap>
#include <QString>
#include "ast/model/logical_line.h"
#include "source_table.h"
#include "structure_issue.h"
#include "ssa_ir.h"

// ---------------------------------------------------------------------------
// ScriptData - 只读区：一个脚本的完整 AST + 跳转标记（扁平，无树）
//
// lines 已经是「完整 AST」：每行是 ast::LogicalLine（含归约后的实参 AST、
// 条件 AST、以及扁平行号控制流字段）。标记区在此之上补充 O(1) 跳转表。
//
// 曾被删掉的三张「整表副本」（endifLines / elseLines / jumpToEnd）运行期无人
// 读，且可以从 lines[i].jumpTo / ifBranches 精确重建：
//   endifLines  <- 该行（IF 或它的分支）的 jumpTo（= ENDIF+1）
//   elseLines   <- SIF 的 jumpTo；IF 族的分支链来自 ifBranches
//   jumpToEnd   <- 收尾行的回边（lines[closer].jumpTo = opener）+ SELECTCASE 的 jumpTo-1
// 保留副本只会给「同一配对」多出一个可能漂移的写点。
// 同一条理由也适用于 jumpTo 本身：它曾经是「行号 -> 目标」的 QHash，与
// lines[i].jumpTo 双写；现在**只有行字段**，读侧是降级器（Exit::target）。
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Address —— 执行位置
//
//   script   : 内存空间（脚本名）
//   fragment : 该脚本的第几个 SsaIr 片段（装载期固定；无分片时只有 0）
//   node     : 片段内的 NodeId
//
// 没有行号字段：源行只在降级/诊断时出现，控制转移完全由 IR 的节点边决定。
// ---------------------------------------------------------------------------
struct Address {
	QString script;
	int fragment = -1;
	execution::NodeId node;
	[[nodiscard]] bool valid() const { return fragment >= 0 && !script.isEmpty() && node.valid(); }
	friend bool operator==(const Address&, const Address&) = default;
};

struct AstTable {
	QList<LogicalLine> lines; // load-time AST, optionally discarded after lowering
	// A lowering job can own just one slice while keeping script-relative PCs.
	int sourceBegin = 0;
	bool ignoreFunctionCase = true;
	bool ignoreGotoCase = true;
	[[nodiscard]] int sourceEnd() const { return sourceBegin + int(lines.size()); }
	[[nodiscard]] const LogicalLine& sourceLineAt(int pc) const { return lines.at(pc - sourceBegin); }

	struct SourceLabel {
		QString name;
		bool isFunction;
	};
	// Position queries need these even when the owning IR fragment is pending.
	QList<int> sourceLineNumbers;
	QMap<int, SourceLabel> sourceLabels;
	[[nodiscard]] int rowCount() const {
		return int(sourceLineNumbers.isEmpty() ? lines.size() : sourceLineNumbers.size());
	}
	[[nodiscard]] int sourceLineNumber(int pc) const {
		return sourceLineNumbers.isEmpty() ? lines.at(pc).position.lineNumber : sourceLineNumbers.at(pc);
	}
	[[nodiscard]] QString labelNameAt(int pc) const;
	void keepSourceIndex();
	void releaseAstRows() { lines.clear(); beforeOptimization.clear(); }
	// 循环配对：开块行（REPEAT/FOR/WHILE/DO） -> 收尾行（REND/NEXT/WEND/LOOP）。
	// **唯一**的开块 -> 收尾索引（读侧 jumpmark::loopEndTarget；只有装载期用：
	// 降级器把配对写进 Exit，分析 Pass 读段视图，运行期不再碰行）。
	// 反方向（收尾 -> 开块）是行字段 lines[closer].jumpTo 的回边；两个方向在
	// jump_markings.cpp 的同一个 if 分支里成对写入，不许各自演化。
	// 为什么不能只留 jumpTo：jumpTo 是控制转移目标，反向多对一（IF 的 jumpTo
	// = ENDIF+1，可以正好落在下一行的 REPEAT 上），行数组上求逆只能整表扫描 —— 见
	// jump_markings.h 里 loopEndTarget 的注释与 test_jump_markings 的契约。
	QHash<int, int>     loopEndLines;
	QHash<int, QList<int>> ifBranches;  // IF 行 -> 其 ELSEIF/ELSE 行列表（C# IfCaseList）
	// TRYC 系异常块的配对（对齐 C# ErbLoader 的 nestStack + JumpToEndCatch）
	//   catchLines    : TRYC 行     -> 配对的 CATCH 行（失败时跳到它**之后**）
	//   endCatchLines : CATCH 行    -> 配对的 ENDCATCH 行（顺序落入时跳到它之后）
	QHash<int, int>     catchLines;
	QHash<int, int>     endCatchLines;
	// TRYCALLLIST/TRYJUMPLIST/TRYGOTOLIST 的配对（对齐 C# callList + JumpTo=ENDFUNC）
	//   funcEntries  : TRY*LIST 行 -> 体内各 FUNC 条目行号（按出现顺序）
	//   endFuncLines : TRY*LIST 行 -> 配对的 ENDFUNC 行（全部候选失败时跳到它**之后**）
	QHash<int, int>        endFuncLines;
	QHash<int, QList<int>> funcEntries;
	// 配对语法的未解析记录：装载期由 jumpmark::buildJumpMarkings 一次写入，
	// 收尾第 5 步（parsecheck::checkStructuresInScript）只读它出诊断。
	// **唯一**一份「哪些结构没配上」的判定 —— 跳转表是它的运行期投影。
	QList<StructureIssue> structureIssues;
	// Save changed rows for the next incremental load, which binds and validates
	// the original expressions again against the new declarations. Restore in
	// reverse order when successive passes changed the same row.
	QList<LogicalLine> beforeOptimization;
};

struct IrData {
	// The full IR is used for analysis, loading-phase queries and eager execution.
	mutable std::optional<execution::SsaIr> ssaIr;
	// 整表 IR 的源位置表（独立于 IR；报错按 CFG 位置查这里）。
	mutable execution::SourceTable sourceTable;
	// 后台片段的编译结果：IR 与它的源位置表一起发布，表跟着 ScriptData 活。
	struct FragmentIr {
		execution::SsaIr ir;
		execution::SourceTable source;
	};
	struct IrFragment {
		mutable std::optional<execution::SsaIr> executable;
		mutable execution::SourceTable source;
		mutable QFuture<FragmentIr> pending;
		[[nodiscard]] bool ready() const { return executable || pending.isResultReadyAt(0); }
	};
	// Background mode indexes each function (or preamble) by its original first PC.
	// The map is fixed before runtime. Only the engine thread publishes results.
	QMap<int, IrFragment> irFragments;
	// 片段的稳定序号（= irFragments 的键序）。Address.fragment 就是这个下标，
	// 运行期不再用行号定位片段。
	QList<int> irFragmentKeys;
	int irSourceRows = 0;
	// perf：区间查询入口。顺序推进时同一函数段连续命中，省掉 irFragmentAt 的
	// QMap 上界查找。缓存本身由 EraParseTable 持有并随当前脚本指针一起失效
	// （见 era_parse_table.h 的 m_irCache*），ScriptData 不参与拷贝语义。
	using FragmentIterator = QMap<int, IrFragment>::const_iterator;
	[[nodiscard]] FragmentIterator irFragmentAt(int pc) const;

	// ---- IR 寻址（运行期唯一入口）--------------------------------------
	[[nodiscard]] int fragmentCount() const;
	// 片段的 SsaIr。后台片段尚未完成时在这里等（与旧 executableIrAt 同语义）。
	[[nodiscard]] const execution::SsaIr* fragmentAt(int ordinal) const;
	[[nodiscard]] int fragmentOrdinalAtSourceRow(int pc) const;   // 装载期/标签解析
	[[nodiscard]] const execution::SsaIr* fragmentForSourceRow(int pc) const;
	[[nodiscard]] Address addressOf(const QString& scriptName, int ordinal, execution::NodeId node) const;
	// 顺序后继：读当前节点的 fallthrough 边（不碰行号）。
	[[nodiscard]] Address advanceFrom(const Address&) const;
	// 热路径：不构造 Address，直接返回下一节点下标（-1 = 段结束）。
	[[nodiscard]] int nextNode(int fragment, int node) const;
	// 标签声明行 -> 执行地址（IR 之外的索引：装载期建好，运行期只查）。
	// 同名 @ 的多份声明各有自己的行，因此这里按行区分，而不是「名字 -> 第一份」。
	QHash<int, Address> labelAddresses;
	void resolveLabelAddresses(const QString& scriptName);
	// 标签 -> 地址：先查声明行索引，再退回片段内的符号表（后台片段尚未定型时）。
	[[nodiscard]] Address labelAddress(const QString& scriptName, const QString& name,
										bool functionLabel, int sourceRow) const;
	[[nodiscard]] const execution::Instruction* instructionAt(const Address&) const;
	// ---- 源位置（IR 之外）------------------------------------------------
	// CFG 位置 -> 源位置。运行期报错只认 NodeId；这里只负责把它翻译成人读位置。
	[[nodiscard]] const execution::SourceTable* sourceTableAt(int ordinal) const;
	[[nodiscard]] const ScriptPosition* sourcePosition(int fragment, int node) const;

	[[nodiscard]] bool executableIrReady(int pc) const;   // 装载期判定（工具/诊断）
	QString             path;           // 源文件路径（供入口点/诊断显示）
};

struct ScriptData : AstTable, IrData {
	const execution::SsaIr& ir() const;
};

#endif  // ERAENGINE_GAMEPROC_SCRIPT_DATA_H
