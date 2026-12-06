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
#include "ast/logical_line.h"
#include "structure_issue.h"
#include "ssa_ir.h"

// ---------------------------------------------------------------------------
// ScriptData - 只读区：一个脚本的完整 AST + 跳转标记（扁平，无树）
//
// lines 已经是「完整 AST」：每行是 ast::LogicalLine（含归约后的实参 AST、
// 条件 AST、以及扁平行号控制流字段）。标记区在此之上补充 O(1) 跳转表。
//
// 曾被删掉的三张「整表副本」（endifLines / elseLines / jumpToEnd）运行期无人
// 读，且可以从 lines[i].jumpTo / ifBranches 精确重建（口径见 test/jump_markings_rebuild.h）：
//   endifLines  <- 该行（IF 或它的分支）的 jumpTo（= ENDIF+1）
//   elseLines   <- SIF 的 jumpTo；IF 族的分支链来自 ifBranches
//   jumpToEnd   <- 收尾行的回边（lines[closer].jumpTo = opener）+ SELECTCASE 的 jumpTo-1
// 保留副本只会给「同一配对」多出一个可能漂移的写点。
// 同一条理由也适用于 jumpTo 本身：它曾经是「行号 -> 目标」的 QHash，与
// lines[i].jumpTo 双写；现在**只有行字段**，读侧走 jumpmark::jumpTarget。
// ---------------------------------------------------------------------------
struct ScriptData {
    QList<LogicalLine> lines; // load-time AST, optionally discarded after lowering
    // A lowering job can own just one slice while keeping script-relative PCs.
    int sourceBegin = 0;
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
    // 循环配对：开块行（REPEAT/FOR/WHILE/DO） -> 收尾行（REND/NEXT/WEND/LOOP）。
    // **唯一**的开块 -> 收尾索引（读侧 jumpmark::loopEndTarget，运行期 5 处）。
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
    // The full IR is used for analysis, loading-phase queries and eager execution.
    mutable std::optional<execution::SsaIr> ssaIr;
    struct IrFragment {
        mutable std::optional<execution::SsaIr> executable;
        mutable QFuture<execution::SsaIr> pending;
        [[nodiscard]] bool ready() const { return executable || pending.isResultReadyAt(0); }
    };
    // Background mode indexes each function (or preamble) by its original first PC.
    // The map is fixed before runtime. Only the engine thread publishes results.
    QMap<int, IrFragment> irFragments;
    int irSourceRows = 0;
    // perf：区间查询入口。顺序推进时同一函数段连续命中，省掉 irFragmentAt 的
    // QMap 上界查找。缓存本身由 EraParseTable 持有并随当前脚本指针一起失效
    // （见 era_parse_table.h 的 m_irCache*），ScriptData 不参与拷贝语义。
    using FragmentIterator = QMap<int, IrFragment>::const_iterator;
    [[nodiscard]] FragmentIterator irFragmentAt(int pc) const;
    [[nodiscard]] bool executableIrReady(int pc) const;
    [[nodiscard]] const execution::SsaIr* executableIrAt(int pc) const;
    const execution::SsaIr& ir() const;
    QString             path;           // 源文件路径（供入口点/诊断显示）
};

#endif  // ERAENGINE_GAMEPROC_SCRIPT_DATA_H
