// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
struct lv2_memory_container;

namespace emucap_rpcs3::lifecycle_state {
enum class Family : std::uint32_t {save_lv2_tag=1,raw_spu_cleanup=2,default_sys_fs_container=3};
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool all_writers_excluded=false,idm_read_locked=false,fxo_cpu_loader_lifetimes_pinned=false;
};
struct ContainerRef {const ::lv2_memory_container* object=nullptr;std::uint32_t guest_id=0;};
using Words=std::vector<std::pair<std::string,std::uint64_t>>;
struct State {Words words;bool operator==(const State&) const=default;};
using Destroy=void(*)(void*) noexcept;
using Reader=bool(*)(const void*,std::span<const ContainerRef>,Words&,std::string&);
struct Binding {
  Family family{};
  std::string_view native_name;
  const void* descriptor=nullptr;
  Destroy destroy=nullptr;
  Reader read=nullptr;
};
struct Entry {
  std::string_view native_name;
  const void* descriptor=nullptr;
  Destroy destroy=nullptr;
  const void* object=nullptr;
};
using Provider=std::array<Binding,2>(*)();
// Startup stores a factory pointer only. It reads exact native descriptor and
// destroy identities after native startup, never calls ctor/dtor/save/service.
void register_provider(Provider);

// Required for EACH family, including verified absence. Caller verifies the
// actual selected runtime profile, compiled-cache coverage and live-actor /
// loader dependencies at THIS generation. Unknown is false, never a blanket
// presence certificate. This function must not mutate native state, service
// work, reacquire IDM, or release the retained freeze/lifetime leases.
using VerifyDependencies=std::function<bool(Family,bool,std::uint64_t,std::string&)>;

// Caller excludes ALL writers and FXO/CPU/loader creation/destruction, pins all
// lifetimes, and retains its existing native IDM read lease through return.
// Container references are borrowed from that same actual IDM enumeration;
// unknown nonzero IDs fail. ID 0 is the native unset sentinel, not an object.
// Public capture reads the actual initialized native census. No native object
// is constructed, destroyed, cleaned up, saved, or serviced by observation.
// raw_spu_cleanup is fieldless but requires the actual raw-SPU ID table and
// count to be zero; nonempty raw state is explicitly unsupported here.
// Native pointer/descriptor bits and padding never enter the witness. Output
// is atomic on every failure; this bundle certifies only these three FXOs.
bool capture(const FrozenBoundary&,std::span<const ContainerRef>,const VerifyDependencies&,State&,std::string&);
// For an already pinned COMPLETE native census of only these three families.
// Names select the family; exact descriptor+destroy identity is mandatory
// before any cast or even fieldless presence is accepted. No name-only path.
bool capture_entries(std::span<const Entry>,const FrozenBoundary&,std::span<const ContainerRef>,
                     const VerifyDependencies&,State&,std::string&);
namespace detail {
bool read_default_container(const void*,std::span<const ContainerRef>,Words&,std::string&);
}
} // namespace emucap_rpcs3::lifecycle_state
