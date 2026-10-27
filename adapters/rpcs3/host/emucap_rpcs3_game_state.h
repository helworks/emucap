// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace emucap_rpcs3::game_state {
struct NativeAccess;
struct FrozenBoundary {std::uint64_t generation=0;bool all_writers_excluded=false;};
struct View {
  bool version_present=false,board_present=false,board_written=false;
  std::uint64_t version=0;
  std::array<std::uint8_t,16> board{};
  std::string board_logical_file;
};
struct State {std::vector<std::pair<std::string,std::uint64_t>> words;bool operator==(const State&) const=default;};
// Resolve only an already-registered backing to a stable logical resource ID.
// No filesystem service, basename guessing, native path hashing or FXO creation.
using ResolveBacking=std::function<std::optional<std::string>(std::string_view)>;
bool valid_boundary(const FrozenBoundary&,std::string&);
bool project(const View&,const FrozenBoundary&,State&,std::string&);
// Caller pins FXO lifetime and excludes all CPU/file/loader/teardown writers.
bool capture(const FrozenBoundary&,const ResolveBacking&,State&,std::string&);
}
