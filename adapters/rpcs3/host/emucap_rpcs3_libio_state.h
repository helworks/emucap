// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

struct libio_sys_config;
class ppu_thread;
struct lv2_event_queue;
namespace emucap_rpcs3 { class PauseCoordinator; }

namespace emucap_rpcs3::libio_state {
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool all_writers_excluded=false,idm_read_locked=false,fxo_cpu_lifetimes_pinned=false;
};
struct PpuRef { const ::ppu_thread* object=nullptr; std::uint32_t guest_id=0; };
struct QueueRef { const ::lv2_event_queue* object=nullptr; std::uint32_t guest_id=0; };
struct State {
  std::vector<std::pair<std::string,std::uint64_t>> words;
  bool operator==(const State&) const=default;
};

// The exact type is hidden in sys_io_.cpp; only its defining-TU observer
// accesses it. Null means verified FXO absence, never an incomplete census.
// Caller keeps its existing native IDM read lease, pins FXO/PPU/queue lifetimes
// and excludes ALL writers, including serialization, creation and destruction.
// References are from the same frozen actual native IDM enumeration. PPU IDs
// must be the corresponding native guest IDs; the typed addresses are identity
// keys only and never dereferenced here. All nonzero stored IDs must resolve,
// even after stop: native stop leaves retained IDs, never silently erase them.
// This captures configuration and links only. Referenced PPU scheduling and
// queue payloads remain owned by their existing independent witnesses.
// No FXO construction, native save/service, input polling or scheduler action.
// Failure preserves output, including lock contention and stale generation.
bool capture(const ::libio_sys_config*,std::span<const PpuRef>,std::span<const QueueRef>,
             const FrozenBoundary&,State&,std::string&);

namespace detail {
bool valid_boundary(const FrozenBoundary&,const PauseCoordinator*,std::string&);
bool project(bool,std::int32_t,std::uint32_t,std::uint32_t,
             std::span<const PpuRef>,std::span<const QueueRef>,const FrozenBoundary&,
             const PauseCoordinator*,State&,std::string&);
}
} // namespace emucap_rpcs3::libio_state
