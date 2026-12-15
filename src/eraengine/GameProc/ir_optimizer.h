/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_IR_OPTIMIZER_H
#define ERAENGINE_GAMEPROC_IR_OPTIMIZER_H

#include "ssa_ir.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

class QThreadPool;

namespace execution {

// ---------------------------------------------------------------------------
// IR 优化节点：并行粒度不是「片段」，而是「片段内的存储单元」
//
// 为什么不能按片段并行：片段的体积极不均匀（一个脚本可能就是一个三千行的
// 函数），按片段派活时线程池里只有一个线程在跑，其余全在等。而 SSA 优化的
// 真正独立单位是**存储单元（cell）** —— 一个单元的 φ 放置只看它自己的定义点
// 和它自己的活跃性，与别的单元无关。于是：
//
//   阶段 A（多片段按片段，单个大片段按节点区间扫描）：结构不变量 + 定义/使用表
//   阶段 B（每条任务 = 一个 (片段, 单元)）：支配边界 + 活跃性 -> φ 插入点
//
// 阶段 B 的任务数 = 全部单元的个数（eraTW 量级是十万级），天然均衡；两个
// 阶段各自是**单层**并行（一条任务不会再往池里投任务，因此不会自我饿死），
// 阶段之间是一次屏障：A 的产物不可变，B 只读它。
//
// 并发契约（这是「更并行」唯一的前提）：
//   * 优化只读 IR（const SsaIr&）、只写自己的输出槽，不碰任何共享可变状态；
//   * 输出槽按输入下标固定，因此合并顺序与线程调度无关；
//   * 结果里所有列表都按 (单元键, 节点) 排序 —— 跨进程可复现。
// ---------------------------------------------------------------------------
struct PhiPlacementFact {
	NodeId node;            // 块首节点：φ 在它之前
	int block = -1;         // 块下标
	int operands = 0;       // 有效（非 undef）操作数个数
	bool trivial = false;   // 所有操作数相同 => 这个 φ 是纯搬运，可删除
};

// 存储单元的键。thisId 是 SsaIr::thisIdAt()：同一个 LOCAL 在不同函数的 this 上
// 是**不同单元**（否则整表 IR 会把两个函数的局部变量混成一个）。
struct CellKey {
	int thisId = 0;
	quint64 name = 0;      // eravar::VariableKey::packed()（空键时退化为名字 intern id）
	QList<qint64> indices; // 完整常量下标元组
	friend bool operator==(const CellKey&, const CellKey&) = default;
};
[[nodiscard]] size_t qHash(const CellKey& key, size_t seed = 0);

struct CellOccurrences {
	CellKey key;
	QList<NodeId> definitions;   // 写：赋值左值 / A op= E / 字符串赋值
	QList<NodeId> uses;          // 读：操作数与条件里出现的这个单元
};

// 阶段 A 的产物：只读、可跨线程共享。
struct FragmentAnalysis {
	qsizetype nodes = 0;
	qsizetype blocks = 0;
	qsizetype loops = 0;
	qsizetype elidedWrites = 0;
	qsizetype constantBranches = 0;
	QList<CellOccurrences> cells;   // 只收「有定义」的单元，按键排序
	QStringList problems;           // 结构不变量违例（空 = 通过）
	[[nodiscard]] bool ok() const { return problems.isEmpty(); }
};

// 阶段 A：结构不变量 + 显式读写统计。动态读计入各固定单元，动态写排除同名变量。
[[nodiscard]] FragmentAnalysis analyzeFragment(const SsaIr& ir);

// 阶段 B 的产物：一个单元的 φ 插入点。
struct CellPhiPlacement {
	CellKey key;
	qsizetype candidates = 0;            // 剪枝前的插入点个数
	QList<PhiPlacementFact> phis;        // 剪枝后（节点序）
};

// 阶段 B：单个单元的 pruned-SSA 放置。纯函数，可并发调用。
// liveIn 由本单元自己的定义/使用算出（块级不动点），不依赖别的单元。
[[nodiscard]] CellPhiPlacement placeCellPhis(const SsaIr& ir, const CellOccurrences& cell);

// 一个并行单元：一片 IR（整表 IR 或一个函数片段）。
struct OptimizationInput {
	const SsaIr* ir = nullptr;
	QString scope;        // 诊断前缀（脚本名 + 片段序号）
};

struct OptimizationSummary {
	qsizetype fragments = 0;
	qsizetype nodes = 0;
	qsizetype blocks = 0;
	qsizetype loops = 0;
	qsizetype cells = 0;
	qsizetype phiSites = 0;
	qsizetype trivialPhis = 0;
	// Static executable rewrites, not analysis candidates or execution counts.
	qsizetype eliminatedOperations = 0;
	qsizetype elidedWrites = 0;
	qsizetype constantBranches = 0;
	QStringList problems;   // 已带 scope 前缀，按输入顺序排列
	// 每个输入片段的 φ 站点数（下标与 OptimizationInput 一一对应）。
	QList<qsizetype> phiSitesPerFragment;
	[[nodiscard]] bool ok() const { return problems.isEmpty(); }
};

// 驱动：阶段 A 与阶段 B 各自单层并行；合并按输入顺序 -> 确定性输出。
// pool 为空时用全局线程池。
[[nodiscard]] OptimizationSummary optimizeAll(const QList<OptimizationInput>& inputs,
											  QThreadPool* pool = nullptr);

// 单片段便利入口（测试/诊断）：复用全局池，单线程对照用 optimizeAll 指定池。
[[nodiscard]] OptimizationSummary optimizeFragment(const SsaIr& ir, const QString& scope = {});

} // namespace execution

#endif