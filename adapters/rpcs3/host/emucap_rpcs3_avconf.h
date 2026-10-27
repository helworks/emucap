// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct avconf_manager;
struct CellAudioInDeviceInfo;
namespace emucap_rpcs3 { class PauseCoordinator; }

namespace emucap_rpcs3::avconf {
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool all_writers_excluded=false,fxo_cpu_aux_lifetimes_pinned=false;
};
struct State {
  std::vector<std::pair<std::string,std::uint64_t>> words;
  bool operator==(const State&) const=default;
};
// Borrow the actual live native object const. Null means verified FXO absence.
// Caller pins FXO/vector/string/CPU/auxiliary lifetimes and excludes ALL writers
// and creation/destruction through return; paused alone cannot establish this.
// The native observer takes a genuine try-only shared read lock. Every actual
// field, reserved byte, physical mode slot and full string byte is retained.
// No native constructor/save/service, device enumeration or microphone polling.
// This witness covers this FXO only; mic_thread/backend state is independent.
// No native pointers, padding, lock bits or allocation capacity enter State.
// Any failure leaves output intact, including busy lock or stale generation.
bool capture(const ::avconf_manager*,const FrozenBoundary&,State&,std::string&);

namespace detail {
struct DeviceRef { const ::CellAudioInDeviceInfo* info=nullptr;std::string_view full_device_name; };
bool valid_boundary(const FrozenBoundary&,const PauseCoordinator*,std::string&);
bool project(bool,std::uint32_t,std::span<const DeviceRef>,const FrozenBoundary&,
             const PauseCoordinator*,State&,std::string&);
}
} // namespace emucap_rpcs3::avconf
