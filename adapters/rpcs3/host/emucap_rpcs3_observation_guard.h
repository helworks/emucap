// Retain actual observation endpoints; callbacks cannot bless a revoked pause.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "emucap_rpcs3_pause.h"
#include <functional>
#include <string>
#include <type_traits>

emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator();

namespace emucap_rpcs3::observation_guard {
// GetRenderer is the pure Native rsx::get_current_renderer accessor in production.
// Caller retains coordinator/renderer/code/producer lifetimes and actual locks
// throughout this single-threaded capture. This class acquires no such leases,
// performs no service/queue operation and never serializes pointer identities.
template<auto GetRenderer> class Guard {
  using Renderer = std::invoke_result_t<decltype(GetRenderer)>;
  static_assert(std::is_pointer_v<Renderer>);
  const PauseCoordinator* const pause_ = emucap_rpcs3_pause_coordinator();
  const Renderer renderer_ = GetRenderer();
  const std::uint64_t generation_;
  const std::function<bool()> callback_;
  std::string revoked_;

  bool reject(std::string& error, const char* why) {
    if (revoked_.empty()) revoked_ = why;
    error = revoked_;
    return false;
  }
public:
  Guard(std::uint64_t generation, const std::function<bool()>& callback)
      : generation_(generation), callback_(callback) {}
  Guard(const Guard&) = delete;
  Guard& operator=(const Guard&) = delete;

  // Endpoint checks only; check() additionally validates the caller's leases.
  bool actual(std::string& error) {
    if (!revoked_.empty()) { error = revoked_; return false; }
    if (!generation_ || !pause_ || emucap_rpcs3_pause_coordinator() != pause_ ||
        !renderer_ || GetRenderer() != renderer_ ||
        emucap_rpcs3_pause_coordinator() != pause_ || !pause_->is_quiescent(generation_) ||
        !renderer_->external_interrupt_lock || !renderer_->external_interrupt_ack)
      return reject(error, "observation actual coordinator/generation or RSX hold/ack revoked");
    return true;
  }

  // A false/throwing verifier or endpoint revocation permanently invalidates
  // THIS capture. A subsequent capture must construct a new guard/retain leases.
  bool check(std::string& error) {
    if (!actual(error)) return false;
    if (!callback_) return reject(error, "observation retained lease verifier missing");
    bool valid = false;
    bool threw = false;
#if defined(__cpp_exceptions)
    try { valid = callback_(); }
    catch (...) { threw = true; }
#else
    valid = callback_();
#endif
    // EMUCAP_OBSERVATION_POST_CALLBACK_CHECK
    if (!actual(error)) return false;
    if (threw) return reject(error, "observation retained lease verifier threw");
    if (!valid) return reject(error, "observation retained lease verifier rejected");
    error.clear();
    return true;
  }
};
} // namespace emucap_rpcs3::observation_guard
