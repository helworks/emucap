// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>
namespace emucap_rpcs3::usio_state {
struct FrozenBoundary {std::uint64_t generation=0;bool all_writers_excluded=false;};
struct View {bool present=false;std::span<const std::uint8_t> backup;std::vector<std::span<const std::uint8_t>> cards;};
struct State {std::vector<std::pair<std::string,std::uint64_t>> words;bool operator==(const State&) const=default;};
// Borrowed spans require pinned FXO lifetime plus full CPU/USB/file/UI writer
// exclusion. This buffer witness does not certify USB handler/poller state.
bool valid_boundary(const FrozenBoundary&,std::string&);
bool project(const View&,const FrozenBoundary&,State&,std::string&);
bool capture(const FrozenBoundary&,State&,std::string&);
}
