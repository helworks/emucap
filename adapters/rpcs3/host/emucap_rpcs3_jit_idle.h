// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace emucap_rpcs3::jit_idle {
enum class Family {allocator,manager};
enum class Activity {compiler,scan,teardown,consumer};
using Destroy=void(*)(void*) noexcept;
struct Identity {std::string_view name;const void* descriptor=nullptr;Destroy destroy=nullptr;};
using Identities=std::array<Identity,2>;
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool all_writers_excluded=false;
  // Independent real loader/compiler/code/FXO/profile/teardown lifetime lease.
  // Quiescence or generic wait acknowledgement cannot establish either proof.
  bool external_lifetime_lease=false;
  bool static_profile_since_birth=false;
};
struct View {
  bool current_static=false,allocator_present=false,manager_present=false;
  const void* allocator=nullptr;const void* manager=nullptr;
  Identities allocator_id{},manager_id{};
  std::vector<std::uint64_t> bucket_sizes;
};
struct State {std::vector<std::pair<std::string,std::uint64_t>> words;bool operator==(const State&) const=default;};
bool born(Family,const void*,bool actual_static,const Identities&,std::string&);
void retired(Family,const void*);
void used(Family,const void*);
class ActivityScope {
public:
  explicit ActivityScope(Activity);~ActivityScope();
  ActivityScope(const ActivityScope&)=delete;
  ActivityScope& operator=(const ActivityScope&)=delete;
};
template<class T> T& compiler_access(T& native){used(Family::allocator,&native);return native;}
bool valid_boundary(const FrozenBoundary&,std::string&);
bool eligible(Family,const void*,const Identities&,std::string&);
bool project(const View&,const FrozenBoundary&,State&,std::string&);
// Defined only at EOF of the actual PPUThread TU. Checks FXO presence without
// construction; all 256 manager read locks remain held through publication.
bool capture(const FrozenBoundary&,State&,std::string&);
}
