// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace id_manager { template<class T> struct id_map; }

namespace emucap_rpcs3::foreign_idm {
using Words=std::vector<std::pair<std::string,std::uint64_t>>;
using Destroy=void(*)(void*) noexcept;
using Projector=bool(*)(const void*,Words&,std::string&);
struct Entry {
  std::string_view name;
  const void* descriptor=nullptr;
  Destroy destroy=nullptr;
  const void* object=nullptr;
};
struct Binding {
  std::string_view name;
  const void* descriptor;
  Destroy destroy;
  Projector project;
};
using Provider=std::array<Binding,2>(*)();

// EOF initializers register ONLY a function pointer. Native template static
// descriptors have unordered dynamic initialization: defer their reads until
// capture, after native startup. Providers only return the two existing exact
// descriptor identities and the typed reader, never create native objects.
void register_provider(Provider);

// Startup registration of the EXACT existing native descriptor, never an
// identity inferred from pointer bits or a similar container's layout.
void register_projector(std::string_view,const void*,Destroy,Projector);

template<class Native> struct Reader;
template<class T> struct Reader<id_manager::id_map<T>> {
  static bool capture(const void* object,Words& output,std::string& error) {
    if(!object) { error="null initialized foreign ID map";return false; }
    // Called only after the registry matches name AND the existing native
    // descriptor AND destroy<T>. This cast returns to precisely the same T
    // that instantiated that descriptor and this callback.
    const auto& map=*static_cast<const id_manager::id_map<T>*>(object);
    if(map.highest_index>map.vec_keys.size()) {
      error="foreign ID allocation cursor exceeds capacity";return false;
    }
    Words words={{"highest_index",map.highest_index},{"capacity",map.vec_keys.size()}};
    for(std::size_t i=0;i<map.vec_keys.size();++i) {
      const auto prefix="slot."+std::to_string(i)+".";
      const bool present=map.vec_data[i].observe()!=nullptr;
      const bool private_present=bool(map.private_copy[i]);
      words.emplace_back(prefix+"value",map.vec_keys[i].value());
      words.emplace_back(prefix+"type",map.vec_keys[i].type());
      words.emplace_back(prefix+"present",present);
      words.emplace_back(prefix+"private_present",private_present);
      // No occupied object/retained reference is covered by metadata alone.
      // Reject before reading object fields; alias relationships are thereby
      // unsupported too, never silently collapsed to presence bits.
      if(present||private_present||map.vec_keys[i].type()!=UINT32_MAX) {
        error="unsupported occupied/reserved foreign ID slot "+std::to_string(i);
        return false;
      }
    }
    output=std::move(words);error.clear();return true;
  }
};
template<class Native>
void register_native(std::string_view name,const void* descriptor,Destroy destroy) {
  register_projector(name,descriptor,destroy,&Reader<Native>::capture);
}
template<class Native>
Binding binding(std::string_view name,const void* descriptor,Destroy destroy) {
  return {name,descriptor,destroy,&Reader<Native>::capture};
}

// Trusted entries must come from the real initialized fixed_typemap iterator.
// Caller excludes native IDM/FXO creation/destruction and ALL writers for one
// acknowledged frozen generation, and holds the native IDM lifetime lock.
// Output is atomic on failure; all 31 known families encode presence, even
// absent families. Unknown initialized IDM families fail; known core5 are
// delegated to their independent owner and never read here.
bool capture_entries(std::span<const Entry>,Words&,std::string&);
bool capture(Words&,std::string&);
std::span<const std::string_view> families();
} // namespace emucap_rpcs3::foreign_idm
