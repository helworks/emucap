// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
struct lv2_memory_container;
namespace emucap_rpcs3::vm_globals {
struct FrozenBoundary {std::uint64_t generation=0;bool all_writers_excluded=false,idm_read_locked=false;};
struct AllocationRef {bool present=false;std::uint32_t container_id=0;};
struct State {std::vector<std::pair<std::string,std::uint64_t>> words;bool operator==(const State&) const=default;};
using ResolveContainer=std::function<std::optional<std::uint32_t>(const ::lv2_memory_container*)>;
bool valid_boundary(const FrozenBoundary&,std::string&);
bool project_memory(bool,std::span<const AllocationRef>,std::array<std::uint32_t,2>,const FrozenBoundary&,State&,std::string&);
bool project_vm(bool,std::uint32_t,std::span<const std::uint32_t>,const FrozenBoundary&,State&,std::string&);
// Implemented in overlays of the actual defining TUs, where hidden types are
// complete. Caller pins FXO/IDM/container lifetimes through the frozen lease.
// Resolve every non-null container, including global FXO ID 0xffffffff; never
// serialize pointer bits or silently replace an unknown container with zero.
bool capture_memory(const FrozenBoundary&,const ResolveContainer&,State&,std::string&);
bool capture_vm(const FrozenBoundary&,State&,std::string&);
}
