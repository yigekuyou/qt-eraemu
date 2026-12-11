// SPDX-License-Identifier: GPL-3.0-or-later
// TSan-friendly console protocol test: real ConsoleBackend projection and input
// validation, with std synchronization so an uninstrumented Qt event dispatcher
// cannot hide ownership edges. Full QML/DBus TSan must additionally instrument Qt.
#include "console_backend.h"
#include "publication_mailbox.h"
#include "graphics_store.h"
#include <QCoreApplication>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

int main(int argc, char** argv) {
	QCoreApplication app(argc, argv);
	(void)GraphicsStore::instance(); // QObject singleton is created before threads.

	// REDRAW 0 suppresses the document snapshot, but a flush still publishes.
	// The pending tail row (snapshot = buffer + 1) must not shift the published
	// base past the consumer's buffer when the next line commits.
	int directErrors = 0;
	{
		ConsoleBackend producer;
		ConsoleBackend consumer;
		consumer.setPublicationConsumer(true);
		producer.setMaxLog(5000);
		producer.setPublicationSink([&](ConsoleBackend::Publication batch) { batch(consumer); });
		producer.print(QStringLiteral("a"));
		producer.flush();
		producer.setRedraw(0);
		producer.print(QStringLiteral("b"));
		producer.newline();
		producer.flush();
		if (consumer.lineCount() != 1 || consumer.lineText(0) != QStringLiteral("ab"))
			++directErrors;
	}

	// A completed newer token may cross an unfinished older token. The GUI
	// mailbox must consume the newest ready snapshot and retain newer work
	// when only an older slot is ready.
	{
		struct ReadyItem {
			int id;
			std::shared_ptr<std::atomic<bool>> complete;
			bool ready() const { return complete->load(std::memory_order_acquire); }
		};
		PublicationMailbox<ReadyItem, 4> unordered;
		auto oldComplete = std::make_shared<std::atomic<bool>>(false);
		auto newComplete = std::make_shared<std::atomic<bool>>(true);
		unordered.push({1, oldComplete});
		unordered.push({2, newComplete});
		auto newer = unordered.take();
		if (!newer || newer->id != 2 || unordered.depth() != 0) ++directErrors;

		auto readyComplete = std::make_shared<std::atomic<bool>>(true);
		auto laterComplete = std::make_shared<std::atomic<bool>>(false);
		unordered.push({3, readyComplete});
		unordered.push({4, laterComplete});
		auto older = unordered.take();
		if (!older || older->id != 3 || unordered.depth() != 1) ++directErrors;
		laterComplete->store(true, std::memory_order_release);
		auto later = unordered.take();
		if (!later || later->id != 4 || unordered.depth() != 0) ++directErrors;
	}

	// The actor reads pending output immediately. A GUI submission queued for
	// an older prompt must not resume a newer wait of the same input type.
	{
		ConsoleBackend producer;
		ConsoleBackend consumer;
		consumer.setPublicationConsumer(true);
		PublicationMailbox<ConsoleBackend::Publication> frames;
		QList<ConsoleBackend::Command> commands;
		consumer.setCommandSink([&](auto command) { commands.append(std::move(command)); });
		producer.setPublicationSink([&](auto batch) { frames.replaceLatest(std::move(batch)); });

		qint64 received = -1;
		QObject::connect(&producer, &ConsoleBackend::inputSubmitted, &producer, [&](qint64 value) {
			received = value;
			producer.notifyInputCommitted(QString::number(value));
		});
		QList<quint64> presented;
		QObject::connect(&consumer, &ConsoleBackend::timedInputPresented, &consumer,
						 [&](quint64 generation) { presented.append(generation); });

		producer.setRedraw(0);
		producer.print(QStringLiteral("first prompt"));
		if (producer.currentLineEmpty() || consumer.lineCount() != 0) ++directErrors;
		execution::InputPlan timed{execution::InputPlan::Kind::Value};
		timed.timed = true;
		producer.notifyInputRequested(timed, QStringLiteral("TINPUT"), {}, false, {}, false, true, 101);
		producer.flush();
		if (auto batch = frames.take()) (*batch)(consumer);
		else ++directErrors;
		if (!consumer.waitingInput() || consumer.lineText(0) != QStringLiteral("first prompt")
			|| presented != QList<quint64>{101}) ++directErrors;
		consumer.submitInput(7);
		if (commands.size() != 1) ++directErrors;

		producer.notifyInputDone();
		producer.print(QStringLiteral("second prompt"));
		producer.notifyInputRequested(timed, QStringLiteral("TINPUT"), {}, false, {}, false, true, 102);
		producer.flush();
		for (const auto& command : commands) command(producer);
		commands.clear();
		if (received != -1 || !producer.waitingInput()) ++directErrors;
		if (auto batch = frames.take()) (*batch)(consumer);
		else ++directErrors;
		if (consumer.lineText(1) != QStringLiteral("second prompt") || presented != QList<quint64>{101, 102})
			++directErrors;
		consumer.submitInput(8);
		consumer.submitInput(9);
		for (const auto& command : commands) command(producer);
		if (received != 8 || producer.waitingInput()) ++directErrors;
	}

	PublicationMailbox<ConsoleBackend::Publication> output;
	std::mutex inputMutex;
	std::condition_variable inputReady;
	int input = -1;
	std::atomic<int> errors = 0;
	std::atomic<bool> finished = false;
	constexpr int rounds = 250;
	std::thread actor([&] {
		ConsoleBackend producer;
		producer.setMaxLog(32);
		producer.setPublicationSink([&](auto batch) { if (!output.push(std::move(batch))) ++errors; });
		qint64 accepted = -1;
		QObject::connect(&producer, &ConsoleBackend::inputSubmitted, &producer,
						 [&](qint64 value) { accepted = value; }, Qt::DirectConnection);
		for (int round = 0; round < rounds; ++round) {
			producer.print(QStringLiteral("prompt-%1").arg(round));
			producer.newline();
			producer.notifyInputRequested(QStringLiteral("INPUT"));
			producer.flush();
			std::unique_lock lock(inputMutex);
			if (!inputReady.wait_for(lock, std::chrono::seconds(5), [&] { return input >= 0; })) {
				++errors;
				break;
			}
			const int supplied = std::exchange(input, -1);
			lock.unlock();
			producer.submitIntegerText(QString::number(supplied));
			if (accepted != round) ++errors;
			producer.notifyInputCommitted(QString::number(supplied));
			producer.print(QStringLiteral("echo-%1").arg(round));
			producer.newline();
			producer.flush();
		}
		finished.store(true, std::memory_order_release);
	});
	ConsoleBackend consumer;
	consumer.setPublicationConsumer(true);
	int next = 0;
	bool gotFinal = false;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
	while (std::chrono::steady_clock::now() < deadline) {
		if (auto batch = output.take()) {
			(*batch)(consumer);
			const auto last = consumer.lineText(consumer.lineCount() - 1);
			if (consumer.waitingInput() && last == QStringLiteral("prompt-%1").arg(next)) {
				{ std::lock_guard lock(inputMutex); input = next++; }
				inputReady.notify_one();
			}
			gotFinal |= last == QStringLiteral("echo-%1").arg(rounds - 1);
		}
		if (finished.load(std::memory_order_acquire) && !output.depth()) break;
		std::this_thread::yield();
	}
	output.close();
	actor.join();
	const bool ok = directErrors == 0 && errors.load() == 0 && gotFinal && next == rounds
					&& output.peak() <= 2;
	std::printf("publication/input rounds=%d final=%d errors=%d direct=%d queuePeak=%zu result=%s\n",
				next, gotFinal, errors.load(), directErrors, output.peak(), ok ? "PASS" : "FAIL");
	return ok ? 0 : 1;
}
