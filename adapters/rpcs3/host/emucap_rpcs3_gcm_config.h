// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
struct gcm_config;
namespace emucap_rpcs3::gcm_config_state {
struct FrozenBoundary {std::uint64_t generation=0;bool all_writers_excluded=false,rsx_acknowledged=false;};
struct State {std::vector<std::pair<std::string,std::uint64_t>> words;bool operator==(const State&) const=default;};
// Null is verified absent FXO. Caller pins its lifetime and retains actual
// CPU/RSX/auxiliary exclusion for this generation through return. Nonconst
// pointer permits locking only; every guest/config field is observed read-only.
bool capture(::gcm_config*,const FrozenBoundary&,State&,std::string&);
}
