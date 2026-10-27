// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>
struct lv2_timer;
namespace emucap_rpcs3::native_timers {
struct Deadline {uint32_t id; uint64_t ticks;};
bool collect(std::vector<Deadline>&, std::string&);
bool deliver(uint32_t id, uint64_t guest_us, std::string&);
// FIRST operation of the actual worker. Private profile services deadlines on
// the scheduled owner instead; ordinary upstream behavior remains unchanged.
bool run_worker();
bool worker_observed();
bool worker_finished(); // Defined in the exact timer-worker TU overlay.
using Words = std::vector<std::pair<std::string, uint64_t>>;
using Resolve = std::function<std::optional<uint32_t>(const lv2_timer*)>;
bool capture_worker(const std::function<bool()>& frozen, const Resolve&, Words&, std::string&);
}
