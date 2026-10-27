// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
struct loaded_npdrm_keys;
namespace emucap_rpcs3::npdrm_keys {
struct FrozenBoundary {std::uint64_t generation=0;bool all_writers_excluded=false;};
struct State {std::vector<std::pair<std::string,std::uint64_t>> words;bool operator==(const State&) const=default;};
// Null means verified absent FXO, never construct it for observation. Caller
// pins its lifetime and excludes all CPU/file/loader key writers until return.
// Native key material joins the private witness; callers must not log it.
bool capture(const ::loaded_npdrm_keys*,const FrozenBoundary&,State&,std::string&);
}
