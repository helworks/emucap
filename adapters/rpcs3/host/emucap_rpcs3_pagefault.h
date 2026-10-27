// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

class cpu_thread;
struct lv2_event_queue;
struct lv2_event_port;
struct page_fault_notification_entries;
struct page_fault_event_entries;

namespace emucap_rpcs3::pagefault {
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool all_writers_excluded=false, idm_read_locked=false, fxo_cpu_lifetimes_pinned=false;
};
struct QueueRef { const ::lv2_event_queue* object=nullptr; std::uint32_t guest_id=0; };
struct PortRef { const ::lv2_event_port* object=nullptr; std::uint32_t guest_id=0; };
using ResolveCpu=std::function<std::optional<std::uint32_t>(const ::cpu_thread*)>;
struct State {
  std::vector<std::pair<std::string,std::uint64_t>> words;
  bool operator==(const State&) const=default;
};

// Caller holds its existing native IDM read lease, pins FXO/CPU/queue/port
// lifetimes, and excludes ALL writers (including FXO/IDM creation/destruction)
// until return. A paused generation alone cannot establish these guarantees.
// Null FXO pointers mean verified absence, never "not enumerated". The live
// native objects are borrowed const; only their genuine mutexes are modified.
// References must come from the same frozen native IDM enumeration. The CPU
// resolver maps only known live CPU addresses to full stable guest CPU IDs
// (which already distinguish native CPU kinds); it must not acquire IDM again,
// dereference unknown pointers, resume execution or call mutating native APIs.
// Notification order is significant. Events are canonical by guest CPU ID.
// Unknown/null/aliased references fail explicitly; failure leaves output intact.
// Capture never constructs FXOs, saves/services native state or hashes pointers.
bool capture(const ::page_fault_notification_entries*, const ::page_fault_event_entries*,
             std::span<const QueueRef>, std::span<const PortRef>,
             const FrozenBoundary&, const ResolveCpu&, State&, std::string&);
} // namespace emucap_rpcs3::pagefault
