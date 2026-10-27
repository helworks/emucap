// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace emucap_rpcs3::service_counters {
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool all_writers_excluded=false;
  bool fxo_cpu_loader_service_lifetimes_pinned=false;
};
struct View {
  bool thread_index_present=false;
  std::uint64_t thread_index=0;
  bool service_event_id_present=false;
  std::uint32_t next_service_event_id=0;
};
struct State {
  std::vector<std::pair<std::string,std::uint64_t>> words;
  bool operator==(const State&) const=default;
};
// Instantiate immediately AFTER each unchanged native local declaration. ADL
// reveals the actual type without moving its scope or calling its function.
namespace ppu_index {
struct Tag {friend auto expose_type(Tag);};
template<class Native> struct ExposeLocalType {
  friend auto expose_type(Tag){return std::type_identity<Native>{};}
};
}
namespace event_id {
struct Tag {friend auto expose_type(Tag);};
template<class Native> struct ExposeLocalType {
  friend auto expose_type(Tag){return std::type_identity<Native>{};}
};
}
// Caller excludes every PPU compiler/loader and config-service/event producer,
// restore/reset and FXO creation/teardown writer, and pins all corresponding
// native lifetimes through return. Atomic loads alone are not a snapshot lease.
// Unknown/default assertions fail, including on verified native absence.
bool valid_boundary(const FrozenBoundary&,std::string&);
bool project(const View&,const FrozenBoundary&,State&,std::string&);
// Native readers obtain initialized objects by their exact ADL-exposed types.
bool observe_ppu(const FrozenBoundary&,View&,std::string&);
bool observe_config(const FrozenBoundary&,View&,std::string&);
// Admission uses both real native readers; project alone cannot prove presence.
// No ctor/dtor, ++, service, save or cleanup call; output changes only on success.
bool capture(const FrozenBoundary&,State&,std::string&);
namespace detail {
template<class Native> void read_ppu(const Native* source,View& view) {
  using Value=decltype(source->index.load());
  static_assert(std::is_unsigned_v<Value>&&sizeof(Value)==8);
  view.thread_index_present=source!=nullptr;
  view.thread_index=source?source->index.load():0;
}
template<class Native> void read_config(const Native* source,View& view) {
  using Value=decltype(source->next_id.load());
  static_assert(std::is_unsigned_v<Value>&&sizeof(Value)==4);
  view.service_event_id_present=source!=nullptr;
  view.next_service_event_id=source?source->next_id.load():0;
}
}
}
