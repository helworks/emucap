// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <shared_mutex>
#include <string>
#include <utility>
#include <vector>
namespace emucap_rpcs3::cpu_limits {
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool all_writers_excluded=false;
  bool fxo_cpu_loader_lifetimes_pinned=false;
};
struct View {
  bool precomp_present=false,disable=false,limits_present=false;
  std::uint32_t max_raw=0,max_spu=0;
};
struct State {std::vector<std::pair<std::string,std::uint64_t>> words;bool operator==(const State&) const=default;};
bool valid_boundary(const FrozenBoundary&,std::string&);
bool project(const View&,const FrozenBoundary&,State&,std::string&);
bool observe_precomp(const FrozenBoundary&,View&,std::string&);
bool observe_spu(const FrozenBoundary&,View&,std::string&);
// Own fields only. Caller pins actual initialized FXO/CPU/loader lifetimes,
// excludes all writers/teardown and retains the actual frozen generation.
// This does not capture compiler work, SPU actors, raw IDs or scheduling.
bool capture(const FrozenBoundary&,State&,std::string&);
namespace detail {
template<class Native> void read_precomp(const Native* source,View& view) {
  view.precomp_present=source!=nullptr;view.disable=source?source->disable.load():false;
}
template<class Native> bool read_spu(const Native* source,View& output,std::string& error) {
  View view=output;view.limits_present=source!=nullptr;view.max_raw=view.max_spu=0;
  if(source) {
    std::shared_lock lock(const_cast<Native*>(source)->mutex,std::try_to_lock);
    if(!lock.owns_lock()){error="native SPU limits mutex is busy";return false;}
    view.max_raw=source->max_raw;view.max_spu=source->max_spu;
  }
  output=std::move(view);error.clear();return true;
}
}
}
