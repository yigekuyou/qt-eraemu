/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_SSA_EXECUTOR_H
#define ERAENGINE_GAMEPROC_SSA_EXECUTOR_H

#include "ssa_ir.h"

#include <QThreadPool>

#include <atomic>
#include <memory>
#include <optional>

namespace execution {

// 多线程执行器：把装载期编好的纯整数程序（SsaIr::Program）交给线程池，
// **提交与取结果都不等待**。适用于 IF 条件和 GUI 打印的操作数：
//
//   引擎线程                 worker 池                 引擎线程
//   snapshot(读存储) ──────▶ evaluate(纯整数运算) ──▶ take + matches 复核
//
// 三条契约（由调用方按顺序使用来保证，类本身不检查）：
//   1. `Program::snapshot()` 只能在引擎线程调用——它是唯一读存储的地方；
//   2. `Program::evaluate()` 不读存储、不碰求值器，因此可并发；
//   3. 消费前必须 `matches()` 复核。失败/未完成就退回串行求值。
//
// 并行只改变「谁先算完」，不改变任何可观察结果：这正是 SSA 给出的保证——程序
// 顺序是数据，求值顺序无所谓。
//
// 成本约束：提交发生在解释器的每几条指令上，所以整个对象**一次分配**：
// 程序、快照、状态、结果都放在同一块内存里，句柄只是 shared_ptr 的拷贝。
class SsaExecutor {
public:
	enum State : qint8 { Pending = 0, Ready = 1, Failed = 2 };

	struct Shared {
		std::shared_ptr<const SsaIr::Program> program;
		SsaIr::Program::Snapshot inputs;
		std::atomic<qint8> state{Pending};
		std::atomic<qint64> value{0};
	};

	// 一次提交的句柄。作业本体由 worker 与句柄共同持有，句柄过期不会悬空。
	struct Job {
		quint64 id = 0;
		int launch = -1;   // 调用方标签（前瞻发起行），执行器不解释
		std::shared_ptr<Shared> shared;
		[[nodiscard]] bool valid() const { return shared && shared->program; }
	};

	// 池饱和（tryStart 失败）时返回 nullopt：不排队、不重试。
	// 排队的唯一后果是到达时再算一次，所以宁可丢掉。
	[[nodiscard]] static std::optional<Job> submit(int launch,
												   std::shared_ptr<const SsaIr::Program> program,
												   SsaIr::Program::Snapshot inputs,
												   QThreadPool* pool = QThreadPool::globalInstance());

	[[nodiscard]] static bool finished(const Job& job) {
		return job.shared && job.shared->state.load(std::memory_order_acquire) != Pending;
	}

	// 只用「算完了且成功」的答案；失败态（除零、溢出、越界快照）一律 nullopt。
	[[nodiscard]] static std::optional<qint64> take(const Job& job) {
		if (!job.shared) return std::nullopt;
		if (job.shared->state.load(std::memory_order_acquire) != Ready) return std::nullopt;
		return job.shared->value.load(std::memory_order_acquire);
	}
};

} // namespace execution

#endif