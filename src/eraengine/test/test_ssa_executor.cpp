/* SPDX-License-Identifier: GPL-3.0-or-later */
// SsaExecutor / SsaIr::Program 的契约测试。
//
// 三件事：
//   1. 线性化程序的整数语义（短路、除零、溢出即「算不出」）与手算一致；
//   2. 随机 DAG 上，线性化求值与一份独立的递归求值逐点相等；
//   3. 提交/复核协议在多线程下确定：同一 (program, snapshot) 在任何线程、
//      任何时刻都得到同一个值；池饱和时 submit 返回 nullopt 而不是排队等待。
#include "ssa_executor.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>
#include <QThreadPool>

#include <cstdio>
#include <random>
#include <thread>
#include <vector>

using execution::SsaExecutor;
using execution::SsaIr;
using Op = SsaIr::Values::Op;

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
	if (ok) return;
	std::printf("FAIL %s\n", what);
	++failures;
}

// ---- 1. 手写用例 ---------------------------------------------------------
struct Builder {
	SsaIr::Program program;
	SsaIr::Program::Snapshot inputs;

	int literal(qint64 value) {
		SsaIr::Program::Node node;
		node.op = Op::Literal;
		node.value = value;
		program.nodes.append(node);
		return int(program.nodes.size() - 1);
	}
	int slot(qint64 value) {
		SsaIr::Program::Node node;
		node.op = Op::RuntimeValue;
		node.value = qint64(inputs.count);
		inputs.values[size_t(inputs.count++)] = value;
		program.nodes.append(node);
		return int(program.nodes.size() - 1);
	}
	int bitAnd(int left, qint64 mask) {
		SsaIr::Program::Node node;
		node.op = Op::BitAndImmediate;
		node.token = TokenType::BIT_AND;
		node.left = left;
		node.value = mask;
		program.nodes.append(node);
		return int(program.nodes.size() - 1);
	}
	int binary(TokenType token, int left, int right) {
		SsaIr::Program::Node node;
		node.op = Op::Binary;
		node.token = token;
		node.left = left;
		node.right = right;
		program.nodes.append(node);
		return int(program.nodes.size() - 1);
	}
	std::shared_ptr<const SsaIr::Program> finish(int root) {
		program.root = root;
		program.scope = eravar::kGlobalScope;
		return std::make_shared<const SsaIr::Program>(program);
	}
};

void checkHandwritten() {
	{
		Builder b;
		const int sum = b.binary(TokenType::PLUS, b.slot(2), b.slot(3));
		const int masked = b.bitAnd(sum, 0xF);
		const auto program = b.finish(masked);
		const auto value = program->evaluate(b.inputs.span());
		expect(value.has_value() && *value == ((2 + 3) & 0xF), "bitand+add");
	}
	{
		Builder b;
		const int product = b.binary(TokenType::MULTIPLY, b.slot(6), b.slot(7));
		const auto program = b.finish(product);
		const auto value = program->evaluate(b.inputs.span());
		expect(value.has_value() && *value == 42, "multiply");
	}
	{   // 除零：算不出，返回 nullopt（由串行求值报错）
		Builder b;
		const int quotient = b.binary(TokenType::DIVIDE, b.slot(1), b.slot(0));
		const auto program = b.finish(quotient);
		expect(!program->evaluate(b.inputs.span()).has_value(), "divide by zero");
	}
	{   // 短路只对 && / || 成立：`0 && (1/0)` 是 0，右侧不该求值。
		Builder b;
		const int zero = b.slot(0);
		const int divide = b.binary(TokenType::DIVIDE, b.slot(1), b.slot(0));
		SsaIr::Program::Node node;
		node.op = Op::Binary;
		node.token = TokenType::AND;
		node.left = zero;
		node.right = divide;
		b.program.nodes.append(node);
		const auto program = b.finish(int(b.program.nodes.size() - 1));
		const auto value = program->evaluate(b.inputs.span());
		expect(value.has_value() && *value == 0, "short circuit");
	}
	{   // 乘法不短路：0 * (1/0) 仍然算不出（与串行求值一致）。
		Builder b;
		const int zero = b.slot(0);
		const int divide = b.binary(TokenType::DIVIDE, b.slot(1), b.slot(0));
		SsaIr::Program::Node node;
		node.op = Op::Binary;
		node.token = TokenType::MULTIPLY;
		node.left = zero;
		node.right = divide;
		b.program.nodes.append(node);
		const auto program = b.finish(int(b.program.nodes.size() - 1));
		expect(!program->evaluate(b.inputs.span()).has_value(), "no multiply short circuit");
	}
	{   // 溢出：算不出（诊断留给串行路径）。
		Builder b;
		const int product = b.binary(TokenType::MULTIPLY, b.slot(std::numeric_limits<qint64>::max()),
									 b.slot(2));
		const auto program = b.finish(product);
		expect(!program->evaluate(b.inputs.span()).has_value(), "overflow");
	}
	{   // 快照比读集短：拒绝求值，而不是越界读。
		Builder b;
		const auto program = b.finish(b.slot(1));
		expect(b.inputs.count == 1, "snapshot recorded");
		expect(!program->evaluate({}).has_value(), "empty snapshot rejected");
		expect(program->evaluate(b.inputs.span()).has_value(), "full snapshot accepted");
	}
}

// ---- 2. 随机 DAG：线性化求值 vs 独立递归求值 -----------------------------
TokenType randomToken(std::mt19937& rng) {
	switch (rng() % 6) {
	case 0: return TokenType::PLUS;
	case 1: return TokenType::MINUS;
	case 2: return TokenType::MULTIPLY;
	case 3: return TokenType::DIVIDE;
	case 4: return TokenType::MODULO;
	default: return TokenType::BIT_AND;
	}
}

// 独立实现：直接按节点数组递归求值，规则与文档一致（除零/溢出 -> 无值）。
// 溢出判断走**无符号幅值**，避免在 oracle 里踩到有符号溢出的 UB。
quint64 magnitude(qint64 value) {
	return value < 0 ? quint64(-(value + 1)) + 1 : quint64(value);
}
bool mulOverflow(qint64 a, qint64 b, qint64& out) {
	const bool negative = (a < 0) != (b < 0);
	const quint64 limit = negative ? quint64(std::numeric_limits<qint64>::max()) + 1
								   : quint64(std::numeric_limits<qint64>::max());
	const quint64 left = magnitude(a);
	const quint64 right = magnitude(b);
	if (right != 0 && left > limit / right) return true;
	const quint64 product = left * right;
	out = negative ? qint64(~product + 1) : qint64(product);
	return false;
}

std::optional<qint64> oracle(const QList<SsaIr::Program::Node>& nodes, int id,
							 const SsaIr::Program::Snapshot& inputs) {
	const auto& node = nodes.at(id);
	if (node.op == Op::Literal) return node.value;
	if (node.op == Op::RuntimeValue) {
		const auto slot = size_t(node.value);
		return slot < size_t(inputs.count) ? std::optional<qint64>(inputs.values[slot]) : std::nullopt;
	}
	if (node.op == Op::BitAndImmediate) {
		if (const auto left = oracle(nodes, node.left, inputs)) return *left & node.value;
		return std::nullopt;
	}
	if (node.op != Op::Binary) return std::nullopt;
	const auto left = oracle(nodes, node.left, inputs);
	if (!left) return std::nullopt;
	const auto right = oracle(nodes, node.right, inputs);
	if (!right) return std::nullopt;
	qint64 out = 0;
	switch (node.token) {
	case TokenType::PLUS:
		if ((*right > 0 && *left > std::numeric_limits<qint64>::max() - *right)
			|| (*right < 0 && *left < std::numeric_limits<qint64>::min() - *right)) return std::nullopt;
		return *left + *right;
	case TokenType::MINUS:
		if ((*right < 0 && *left > std::numeric_limits<qint64>::max() + *right)
			|| (*right > 0 && *left < std::numeric_limits<qint64>::min() + *right)) return std::nullopt;
		return *left - *right;
	case TokenType::MULTIPLY:
		if (mulOverflow(*left, *right, out)) return std::nullopt;
		return out;
	case TokenType::DIVIDE:
		if (*right == 0) return std::nullopt;
		if (*left == std::numeric_limits<qint64>::min() && *right == -1) return std::nullopt;
		return *left / *right;
	case TokenType::MODULO:
		if (*right == 0) return std::nullopt;
		return *left % *right;
	case TokenType::BIT_AND:
		return *left & *right;
	default:
		return std::nullopt;
	}
}

void checkRandomDags() {
	std::mt19937 rng(20261209);
	for (int round = 0; round < 200; ++round) {
		Builder b;
		const int width = 4;
		for (int i = 0; i < width; ++i) b.slot(qint64(rng() % 200) - 100);
		QList<int> leaves;
		for (int i = 0; i < width; ++i) leaves.append(i);   // 前 width 个节点就是槽
		const int operations = 8 + int(rng() % 40);
		int root = 0;
		for (int i = 0; i < operations; ++i) {
			const int left = leaves.at(size_t(rng() % size_t(leaves.size())));
			const int right = leaves.at(size_t(rng() % size_t(leaves.size())));
			root = b.binary(randomToken(rng), left, right);
			leaves.append(root);
		}
		const auto program = b.finish(root);
		const auto expected = oracle(b.program.nodes, root, b.inputs);
		const auto actual = program->evaluate(b.inputs.span());
		if (expected.has_value() != actual.has_value()
			|| (expected && *expected != *actual)) {
			std::printf("FAIL random dag round=%d expected=%s actual=%s\n", round,
						expected ? qPrintable(QString::number(*expected)) : "none",
						actual ? qPrintable(QString::number(*actual)) : "none");
			++failures;
			return;
		}
	}
}

// ---- 3. 提交/复核协议 -----------------------------------------------------
void checkExecutor() {
	QThreadPool::globalInstance()->setMaxThreadCount(qMax(2, QThread::idealThreadCount()));
	std::mt19937 rng(7);
	QList<std::shared_ptr<const SsaIr::Program>> programs;
	QList<SsaIr::Program::Snapshot> snapshots;
	QList<std::optional<qint64>> expected;
	for (int i = 0; i < 400; ++i) {
		Builder b;
		b.slot(qint64(rng() % 1000));
		b.slot(qint64(rng() % 1000));
		int root = 1;
		for (int op = 0; op < 50; ++op)
			root = b.binary(randomToken(rng), root, int(rng() % 2));
		programs.append(b.finish(root));
		snapshots.append(b.inputs);
		expected.append(programs.last()->evaluate(b.inputs.span()));
	}

	QList<SsaExecutor::Job> jobs;
	jobs.reserve(programs.size());
	for (int i = 0; i < programs.size(); ++i) {
		if (auto job = SsaExecutor::submit(i, programs.at(i), snapshots.at(i)))
			jobs.append(std::move(*job));
	}
	// 池饱和时提交会被拒绝——那不是错误，只是这轮没并行。至少要有几条成功。
	expect(!jobs.isEmpty(), "executor accepts work");

	const auto start = std::chrono::steady_clock::now();
	while (!jobs.isEmpty()) {
		for (qsizetype i = 0; i < jobs.size();) {
			const auto value = SsaExecutor::take(jobs.at(i));
			if (!value && !SsaExecutor::finished(jobs.at(i))) {
				++i;
				continue;
			}
			const int index = jobs.at(i).launch;
			expect(value.has_value() == expected.at(index).has_value(), "executor result kind");
			if (value && expected.at(index)) expect(*value == *expected.at(index), "executor result");
			jobs.removeAt(i);
		}
		if (std::chrono::steady_clock::now() - start > std::chrono::seconds(30)) break;
	}
	expect(jobs.isEmpty(), "executor drains");

	// 同一 (program, snapshot) 被 8 个线程同时求值：必须逐次一致。
	const auto program = programs.first();
	const auto snapshot = snapshots.first();
	const auto snapshotSpan = snapshot.span();
	const auto want = expected.first();
	std::atomic<int> mismatches{0};
	std::vector<std::thread> threads;
	for (int t = 0; t < 8; ++t) {
		threads.emplace_back([&] {
			for (int i = 0; i < 2000; ++i) {
				const auto got = program->evaluate(snapshotSpan);
				if (got.has_value() != want.has_value() || (got && *got != *want)) ++mismatches;
			}
		});
	}
	for (auto& thread : threads) thread.join();
	expect(mismatches.load() == 0, "concurrent evaluate is deterministic");

	// 无读集的程序不依赖存储，matches 对任意快照都为真。
	Builder empty;
	const auto constant = empty.finish(empty.literal(7));
	const auto value = constant->evaluate({});
	expect(value.has_value() && *value == 7, "constant program");
}

} // namespace

int main(int argc, char** argv) {
	QCoreApplication app(argc, argv);
	checkHandwritten();
	checkRandomDags();
	checkExecutor();
	std::printf("ssa_executor failures=%d result=%s\n", failures, failures == 0 ? "PASS" : "FAIL");
	return failures == 0 ? 0 : 1;
}