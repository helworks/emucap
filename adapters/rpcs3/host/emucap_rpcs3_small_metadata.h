// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
namespace emucap_rpcs3::small_metadata {
struct FrozenBoundary {std::uint64_t generation=0;bool all_writers_excluded=false;};
struct View {
  bool exec_present=false,eula_present=false,trophy_present=false;
  std::uint32_t execdata=0,eula_status=0;
  bool eula_check_registered=false,eula_show_registered=false;
  std::string trophy_name;
};
struct State {std::vector<std::pair<std::string,std::uint64_t>> words;bool operator==(const State&) const=default;};
bool valid_boundary(const FrozenBoundary&,std::string&);
bool project(const View&,const FrozenBoundary&,State&,std::string&);
bool observe_exec(const FrozenBoundary&,View&,std::string&);
bool observe_eula(const FrozenBoundary&,View&,std::string&);
bool observe_trophy(const FrozenBoundary&,View&,std::string&);
// Caller pins all FXO/CPU/UI/loader/teardown writers. Native aggregate capture
// also validates actual Sysutil opaque-queue and active-frame guards. Sysutil
// registry fields remain part of that family's independent semantic witness.
bool capture(const FrozenBoundary&,State&,std::string&);
}
