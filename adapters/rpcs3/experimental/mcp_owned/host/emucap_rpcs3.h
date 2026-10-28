// emucap producer hooks for RPCS3 (see emucap_rpcs3.cpp).
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "emucap_rpcs3_pause.h"

#include <atomic>
#include <cstdint>
#include <condition_variable>
#include <mutex>
#include <string>

namespace rsx { class thread; }

// Held buttons for cellPad port 0 (active once the producer is connected).
extern std::atomic<bool> g_emucap_pad_active;
extern std::atomic<uint32_t> g_emucap_pad_digital1;
extern std::atomic<uint32_t> g_emucap_pad_digital2;
struct EmucapRpcs3InputTuple {bool active;uint32_t digital1,digital2;};
// Private Native overlay supplies the gate-backed tuple; ordinary mode keeps
// legacy loads and makes no claim of cross-field atomic device state.
EmucapRpcs3InputTuple emucap_rpcs3_read_input_tuple();

// Explicit, cancellable boot completion. Initial emulator "stopped" is not success.
class EmucapRpcs3Boot {
public:
	void complete(bool success, const std::string& error) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (done_) return;
		done_ = true;
		error_ = success ? "" : (error.empty() ? "RPCS3 boot failed" : error);
		cv_.notify_all();
	}
	bool wait(std::string& error) {
		std::unique_lock<std::mutex> lock(mutex_);
		cv_.wait(lock, [this] { return done_ || cancelled_; });
		error = !error_.empty() ? error_ : (cancelled_ ? "RPCS3 startup cancelled" : "");
		return error.empty();
	}
	void cancel() {
		std::lock_guard<std::mutex> lock(mutex_);
		cancelled_ = true;
		cv_.notify_all();
	}
	bool cancelled() const {
		std::lock_guard<std::mutex> lock(mutex_);
		return cancelled_;
	}
private:
	mutable std::mutex mutex_;
	std::condition_variable cv_;
	bool done_ = false, cancelled_ = false;
	std::string error_;
};

bool emucap_rpcs3_start_frozen_requested();
void emucap_rpcs3_boot_completed(bool success, const std::string& error);
void emucap_rpcs3_stop();
// Main thread, before the game boots: start the asynchronous producer lifecycle.
void emucap_rpcs3_start(const std::string& content);
// RSX thread, once per emulated flip.
void emucap_rpcs3_on_flip(rsx::thread* rsx, unsigned buffer);

// Null for an unmanaged RPCS3 session. Native RSX holds retain their separate acknowledgement.
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator();
