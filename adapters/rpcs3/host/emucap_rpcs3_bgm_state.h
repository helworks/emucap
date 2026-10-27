// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
struct CellSysutilBgmPlaybackStatus;
struct CellSysutilBgmPlaybackExtraParam;
namespace emucap_rpcs3::bgm_state {
struct FrozenBoundary {std::uint64_t generation=0;bool all_writers_excluded=false;};
struct State {std::vector<std::pair<std::string,std::uint64_t>> words;bool operator==(const State&) const=default;};
bool valid_boundary(const FrozenBoundary&,std::string&);
// Both pointers null means verified absent FXO. Caller pins the native object
// and excludes every CPU/UI/auxiliary writer; the native reader also holds mtx.
bool project(const ::CellSysutilBgmPlaybackStatus*,const ::CellSysutilBgmPlaybackExtraParam*,const FrozenBoundary&,State&,std::string&);
bool capture(const FrozenBoundary&,State&,std::string&);
}
