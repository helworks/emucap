// Logical FIFO ownership for IOSU services. No host clock participates in dispatch.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <stdexcept>

namespace emucap_cemu_ios {
class Dispatch {
	std::mutex mutex_;
	std::condition_variable cv_;
	std::deque<uint64_t> pending_;
	uint64_t next_ = 1, active_ = 0;
public:
	uint64_t enqueue() {
		std::lock_guard lock(mutex_);
		const uint64_t ticket = next_++;
		pending_.push_back(ticket);
		cv_.notify_all();
		return ticket;
	}
	void acquire(uint64_t ticket) {
		std::unique_lock lock(mutex_);
		if (std::find(pending_.begin(), pending_.end(), ticket) == pending_.end())
			throw std::logic_error("IOSU dispatch ticket missing or already consumed");
		cv_.wait(lock, [&] { return active_ == 0 && !pending_.empty() && pending_.front() == ticket; });
		pending_.pop_front();
		active_ = ticket;
	}
	void release(uint64_t ticket) {
		std::lock_guard lock(mutex_);
		if (!ticket || active_ != ticket) throw std::logic_error("IOSU dispatch ownership mismatch");
		active_ = 0;
		cv_.notify_all();
	}
	void wait_quiet() {
		std::unique_lock lock(mutex_);
		cv_.wait(lock, [&] { return active_ == 0 && pending_.empty(); });
	}
};
} // namespace emucap_cemu_ios
