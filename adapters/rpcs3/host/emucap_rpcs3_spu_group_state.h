// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace emucap_rpcs3::spu_group_state {
using Words=std::vector<std::pair<std::string,std::uint64_t>>;
enum class Presence : std::uint32_t { fxo_uninitialized, absent, present };
struct View { Presence presence=Presence::fxo_uninitialized; std::int32_t state=0; };
using Reader=View(*)();
// Startup registration stores a function pointer only, never accesses FXO.
void register_reader(Reader);
// The predicate must validate THIS generation against the real retained native
// freeze, all syscall/FXO writers and FXO lifecycle exclusion. Caller retains
// its native lifetime read lock; this helper never nests that lock or constructs
// objects. A paused flag alone does not meet this contract.
using Frozen=std::function<bool(std::uint64_t)>;
bool capture(const Frozen&,std::uint64_t generation,Words&,std::string&);

namespace local_type {
// Compile-time exposure of the original function-local type. The local native
// definition and identity remain untouched; no native member/layout additions.
struct Tag { friend auto exposed(Tag); };
template<class Native> struct Expose {
    friend auto exposed(Tag) { return std::type_identity<Native>{}; }
};
}
}
