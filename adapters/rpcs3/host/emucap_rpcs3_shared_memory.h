// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace emucap_rpcs3::shared_memory {
using Words = std::vector<std::pair<std::string,std::uint64_t>>;
struct State { std::uint32_t guest_id=0; Words words; };
struct BackingState {
  std::uint32_t logical_id=0;
  std::uint64_t bytes=0, digest=0;
};
namespace detail {
inline bool fail(std::string& error,const char* text) { error=text;return false; }
inline void word(State& state,std::string key,std::uint64_t value) {
  state.words.emplace_back(std::move(key),value);
}
}
// Pin the native container and exclude all accounting/mapping/IDM writers at
// the SAME acknowledged generation as CPU, RAM and devices. The global native
// container has guest ID 0xffffffff; null memory.ct means system memory instead.
template<class Container>
bool capture_container(const Container& container,State& output,std::string& error) {
  State state{static_cast<std::uint32_t>(container.id),{}};
  detail::word(state,"schema",1);
  detail::word(state,"size",container.size);
  detail::word(state,"used",container.used.load());
  output=std::move(state);error.clear();return true;
}

// Pure projection: no map_self(), allocation, serializer or native service.
// Caller must hold/pin every shm wrapper, backing and container, and exclude all
// writers. observe() borrows the atomic wrapper under that exclusion and does
// not copy/increment native shared_ptr ownership.
//
// reader(const utils::shm&, BackingState&, error) MUST read every byte of size()
// from an existing frozen read view (guest sudo alias or existing shm.get()).
// An unavailable/unmapped view fails; never manufacture zero bytes or map_self.
// Resolve alias identity using the lowest enumerated guest memory ID referring
// to that actual backing. Native pointers and callback identity never enter the
// stream. A zero digest is valid only after an explicitly successful full read.
// Inventory all LV2 memory objects AND the separate IDM/global container family;
// this helper alone does not certify the entire kernel domain.
template<class Memory,class Reader>
bool capture(std::uint32_t id,const Memory& memory,Reader&& reader,
             State& output,std::string& error) {
  if(!id)return detail::fail(error,"shared memory has no guest ID");
  State state{id,{}};
  detail::word(state,"schema",1);
  detail::word(state,"exists",memory.exists.load());
  detail::word(state,"size",memory.size);
  detail::word(state,"align",memory.align);
  detail::word(state,"flags",memory.flags);
  detail::word(state,"key",memory.key);
  detail::word(state,"pshared",memory.pshared);
  detail::word(state,"system_handle",memory.system_handle);
  detail::word(state,"counter",memory.counter.load());
  detail::word(state,"external_refs",memory.external_refs.load());
  detail::word(state,"container.present",memory.ct!=nullptr);
  if(memory.ct) {
    detail::word(state,"container.id",static_cast<std::uint32_t>(memory.ct->id));
    detail::word(state,"container.size",memory.ct->size);
    detail::word(state,"container.used",memory.ct->used.load());
  }
  const auto* holder=memory.shm.observe();
  if(holder && !*holder)return detail::fail(error,"shared memory has an empty native backing wrapper");
  detail::word(state,"backing.present",holder!=nullptr);
  if(holder) {
    const auto& backing=**holder;
    BackingState captured;
    if(!reader(backing,captured,error)) {
      if(error.empty())error="shared memory backing has no complete frozen read view";
      return false;
    }
    if(!captured.logical_id || captured.bytes!=memory.size || captured.bytes!=backing.size())
      return detail::fail(error,"shared memory backing identity or full byte extent is unknown");
    detail::word(state,"backing.logical_id",captured.logical_id);
    detail::word(state,"backing.bytes",captured.bytes);
    detail::word(state,"backing.digest",captured.digest);
    detail::word(state,"backing.flags",backing.flags());
    detail::word(state,"backing.info",backing.info);
  }
  output=std::move(state);error.clear();return true;
}
}
