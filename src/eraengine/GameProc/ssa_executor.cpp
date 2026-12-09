/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ssa_executor.h"

namespace execution {

std::optional<SsaExecutor::Job> SsaExecutor::submit(int launch,
													std::shared_ptr<const SsaIr::Program> program,
													SsaIr::Program::Snapshot inputs,
													QThreadPool* pool) {
	if (!program || !pool) return std::nullopt;
	static std::atomic<quint64> nextId{1};
	auto shared = std::make_shared<Shared>();
	shared->program = std::move(program);
	shared->inputs = inputs;
	Job job;
	job.id = nextId.fetch_add(1, std::memory_order_relaxed);
	job.launch = launch;
	job.shared = shared;

	// 作业只持有这一块共享内存；调用方随后丢弃句柄也安全。
	const bool started = pool->tryStart([shared] {
		qint8 result = Failed;
		try {
			if (const auto evaluated = shared->program->evaluate(shared->inputs.span())) {
				shared->value.store(*evaluated, std::memory_order_relaxed);
				result = Ready;
			}
		} catch (...) {
			// 并行求值不承担诊断：失败一律退回串行路径，由它报错。
		}
		shared->state.store(result, std::memory_order_release);
	});
	if (!started) return std::nullopt;
	return job;
}

} // namespace execution