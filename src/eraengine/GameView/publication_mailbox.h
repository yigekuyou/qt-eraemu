// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>

// A bounded batch channel. The interpreter may wait for capacity; the GUI
// uses try_lock and never waits for a producer. Closing wakes a blocked writer.
template<class T, std::size_t Capacity = 2>
class PublicationMailbox {
public:
	bool push(T batch) {
		std::unique_lock lock(m_mutex);
		m_space.wait(lock, [this] { return m_closed || m_batches.size() < Capacity; });
		if (m_closed) return false;
		m_batches.push_back(std::move(batch));
		m_depth.store(m_batches.size(), std::memory_order_release);
		auto peak = m_peak.load(std::memory_order_relaxed);
		while (peak < m_batches.size()
			   && !m_peak.compare_exchange_weak(peak, m_batches.size(), std::memory_order_relaxed)) {}
		return true;
	}

	bool tryPush(T&& batch) {
		std::unique_lock lock(m_mutex, std::try_to_lock);
		if (!lock || m_closed || m_batches.size() == Capacity) return false;
		m_batches.push_back(std::move(batch));
		m_depth.store(m_batches.size(), std::memory_order_release);
		auto peak = m_peak.load(std::memory_order_relaxed);
		while (peak < m_batches.size()
			   && !m_peak.compare_exchange_weak(peak, m_batches.size(), std::memory_order_relaxed)) {}
		return true;
	}

	// A latency-sensitive response supersedes earlier complete snapshots.
	// Producers may take this lock; consumers always use try_lock.
	bool replaceLatest(T batch) {
		std::unique_lock lock(m_mutex);
		if (m_closed) return false;
		if constexpr (requires(T& latest, const T& earlier) { latest.merge(earlier); })
			for (const auto& earlier : m_batches) batch.merge(earlier);
		m_batches.clear();
		m_batches.push_back(std::move(batch));
		m_depth.store(1, std::memory_order_release);
		auto peak = m_peak.load(std::memory_order_relaxed);
		while (peak < 1 && !m_peak.compare_exchange_weak(peak, 1, std::memory_order_relaxed)) {}
		return true;
	}

	std::optional<T> take() {
		std::unique_lock lock(m_mutex, std::try_to_lock);
		if (!lock || m_batches.empty()) return {};
		// A later immutable snapshot may finish before an earlier one. Select
		// the newest ready slot, while retaining newer unfinished slots for a
		// later drain. This is the mailbox-level out-of-order handoff.
		auto selected = m_batches.end();
		if constexpr (requires(const T& batch) { batch.ready(); }) {
			for (auto it = m_batches.end(); it != m_batches.begin();) {
				--it;
				if (it->ready()) {
					selected = it;
					break;
				}
			}
		} else {
			selected = std::prev(m_batches.end());
		}
		if (selected == m_batches.end()) return {};
		T batch = std::move(*selected);
		if constexpr (requires(T& latest, const T& earlier) { latest.merge(earlier); })
			for (auto it = m_batches.begin(); it != selected; ++it) batch.merge(*it);
		m_batches.erase(m_batches.begin(), std::next(selected));
		m_depth.store(m_batches.size(), std::memory_order_release);
		lock.unlock();
		m_space.notify_one();
		return batch;
	}

	void close() {
		{ std::lock_guard lock(m_mutex); m_closed = true; }
		m_space.notify_all();
	}
	std::size_t depth() const { return m_depth.load(std::memory_order_acquire); }
	std::size_t peak() const { return m_peak.load(std::memory_order_relaxed); }
private:
	mutable std::mutex m_mutex;
	std::condition_variable m_space;
	std::deque<T> m_batches;
	bool m_closed = false;
	std::atomic<std::size_t> m_depth = 0;
	std::atomic<std::size_t> m_peak = 0;
};
