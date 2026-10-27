// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
namespace emucap_rpcs3::hle_boot_state {
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool all_writers_excluded=false;
  bool fxo_hle_loader_lifetimes_pinned=false;
};
// Required even for absence: complete actual HLE variable/linkage bindings,
// no upstream restore/finalization path since birth, and no retained loader,
// teardown, callback or HLE work outside the retained native lifetime lease.
// The fieldless hle_vars_save object owns NONE of those global bindings.
// Unknown/default is unsupported. Never run its serializer to inspect state.
using VerifyDependencies=std::function<bool(std::uint64_t,std::string&)>;
struct View {
  bool locks_present=false,variables_marker_present=false;
  std::int64_t lock_value=0;
};
struct State {
  std::vector<std::pair<std::string,std::uint64_t>> words;
  bool operator==(const State&) const=default;
};
namespace marker {
struct Tag {friend auto expose_type(Tag);};
template<class Native> struct ExposeLocalType {
  friend auto expose_type(Tag){return std::type_identity<Native>{};}
};
}
bool valid_boundary(const FrozenBoundary&,std::string&);
bool project(const View&,const FrozenBoundary&,const VerifyDependencies&,State&,std::string&);
bool observe_native(const FrozenBoundary&,View&,std::string&);
bool capture(const FrozenBoundary&,const VerifyDependencies&,State&,std::string&);
namespace detail {
template<class Native> void read_locks(const Native* source,View& view) {
  view.locks_present=source!=nullptr;
  view.lock_value=source?source->lock_val.load():0;
}
template<class Native> void read_marker(const Native* source,View& view) {
  static_assert(std::is_empty_v<Native>);
  view.variables_marker_present=source!=nullptr;
}
}
}
