// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <shared_mutex>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace emucap_rpcs3::boot_tags {
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool all_writers_excluded=false;
  bool fxo_cpu_loader_ui_lifetimes_pinned=false;
};
enum class Dependency : std::uint32_t {
  none_from_birth=1, postponed_init_idle=2, upstream_pause_ui_idle=3
};
// Required even when all three FXOs are absent. Unknown/default is false.
// Prove no upstream restore since process birth; no queued OR detached/in-flight
// PostponeInitCode closure; no upstream Pause/UI producer or queued/in-flight
// callable since process birth (not merely an apparently idle current worker).
// Retain every producer/loader/UI/FXO teardown exclusion through owner return.
// A generic pause ACK, empty visible queue, current null deserializer or null
// thread pointer alone proves none of these dependencies. Must not service work.
using VerifyDependency=std::function<bool(Dependency,std::uint64_t,std::string&)>;
enum class NativeLoad { unknown, no_deserializer, deserializer_present };
struct View {
  bool init_present=false,init_pushed=false;
  std::uint32_t init_inited=0;
  bool awake_present=false,awake_pushed=false;
  std::uint64_t awake_count=0;
  bool pause_present=false,pause_thread_nonnull=false;
  NativeLoad native_load=NativeLoad::unknown;
};
struct State {
  std::vector<std::pair<std::string,std::uint64_t>> words;
  bool operator==(const State&) const=default;
};
// Compile-time exposure AFTER the unchanged local declarations; preserves the
// original native enclosing function/block and creates no runtime FXO object.
namespace init {
struct Tag {friend auto expose_type(Tag);};
template<class Native> struct ExposeLocalType {
  friend auto expose_type(Tag){return std::type_identity<Native>{};}
};
}
namespace awake {
struct Tag {friend auto expose_type(Tag);};
template<class Native> struct ExposeLocalType {
  friend auto expose_type(Tag){return std::type_identity<Native>{};}
};
}
namespace pause_message {
struct Tag {friend auto expose_type(Tag);};
template<class Native> struct ExposeLocalType {
  friend auto expose_type(Tag){return std::type_identity<Native>{};}
};
}
bool valid_boundary(const FrozenBoundary&,std::string&);
// Projection only; native admission must use capture so current load state and
// all three exact native local types are actually observed. Nonpristine state,
// any retained PPU map entry and ANY nonnull pause worker explicitly reject.
bool project(const View&,const FrozenBoundary&,const VerifyDependency&,State&,std::string&);
bool observe_ppu(const FrozenBoundary&,View&,std::string&);
bool observe_system(const FrozenBoundary&,View&,std::string&);
bool capture(const FrozenBoundary&,const VerifyDependency&,State&,std::string&);
namespace detail {
// Field readers for already pinned exact native types. These are not admission
// APIs and cannot replace the generation, provenance and dependency checks.
template<class Native> bool read_init(const Native* source,View& output,std::string& error) {
  View view=output;view.init_present=source!=nullptr;
  view.init_pushed=source?source->pushed:false;
  view.init_inited=source?source->inited.load():0;
  output=std::move(view);error.clear();return true;
}
template<class Native> bool read_awake(const Native* source,View& output,std::string& error) {
  View view=output;view.awake_present=source!=nullptr;
  view.awake_pushed=false;view.awake_count=0;
  if(source) {
    std::shared_lock lock(const_cast<Native*>(source)->dummy,std::try_to_lock);
    if(!lock.owns_lock()){error="awake_pushed native mutex is busy";return false;}
    view.awake_pushed=source->pushed;view.awake_count=source->awake_ppus.size();
  }
  output=std::move(view);error.clear();return true;
}
template<class Native> bool read_pause(const Native* source,View& output,std::string& error) {
  View view=output;view.pause_present=source!=nullptr;
  view.pause_thread_nonnull=source&&static_cast<bool>(source->m_thread);
  output=std::move(view);error.clear();return true;
}
}
}
