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

// Private capture provenance only. Pointer identities never enter Guest words
// or JSON; the Native adapter checks them against its CURRENT retained cut.
struct Origin {
  std::uint64_t generation=0,serial=0;
  const void* reader=nullptr;
  const void* idm_lock=nullptr;
  bool operator==(const Origin&) const=default;
};
using VerifyCut=std::function<bool(const Origin&,std::string&)>;
inline bool collect_individual_providers(std::span<const Provider> providers,const Origin& origin,
    const VerifyCut& held,std::vector<Binding>& output,std::string& error) {
  output.clear();
  if(!held||providers.size()!=3){error="three guarded lifecycle providers required";return false;}
#if defined(__cpp_exceptions)
  try {
#endif
    std::vector<Binding> result;
    for(size_t i=0;i<providers.size();++i) {
      if(!providers[i]){error="null lifecycle provider";return false;}
      for(size_t j=0;j<i;++j)if(providers[i]==providers[j]) {
        error="duplicate lifecycle provider registration";return false;
      }
      if(!held(origin,error))return false;
      const auto pair=providers[i]();
      if(!held(origin,error))return false;
      result.insert(result.end(),pair.begin(),pair.end());
    }
    if(!held(origin,error))return false;
    output=std::move(result);error.clear();return true;
#if defined(__cpp_exceptions)
  }catch(...) {
    try{(void)held(origin,error);}catch(...){}
    output.clear();error="individual lifecycle provider threw";return false;
  }
#endif
}
enum class Outcome {captured,absent,unsupported};
struct FamilyCapture {
  Family family{};
  Origin origin;
  bool presence_known=false,present=false;
  Outcome outcome=Outcome::unsupported;
  Words words;
  std::string reason;
  bool operator==(const FamilyCapture&) const=default;
};
struct Individual {
  Origin origin;
  std::vector<FamilyCapture> families;
  bool operator==(const Individual&) const=default;
};
inline std::string_view family_name(Family family) {
  switch(family) {
  case Family::save_lv2_tag:return "save_lv2_tag";
  case Family::raw_spu_cleanup:return "raw_spu_cleanup";
  case Family::default_sys_fs_container:return "default_sys_fs_container";
  }
  return {};
}
// Shared pure transaction used by the ACTUAL Native producer. A false cut is
// fatal/atomic; unknown class dependencies yield a named unsupported row and
// authorize NO typed read. Absence does not add an initialized census entry.
inline bool project_individual(std::span<const Entry> entries,std::span<const Binding> bindings,
    const Origin& origin,std::span<const ContainerRef> refs,const VerifyCut& held,
    const VerifyDependencies& dependencies,Individual& output,std::string& error) {
  output={};
  auto fail=[&](const char* why){error=why;return false;};
  if(!origin.generation||!origin.serial||!origin.reader||!origin.idm_lock||!held)
    return fail("individual lifecycle capture requires actual nonzero current origin");
#if defined(__cpp_exceptions)
  try {
#endif
    if(!held(origin,error))return false;
    std::array<const Binding*,3> typed{};
    std::array<unsigned,3> counts{};
    for(size_t i=0;i<bindings.size();++i) {
      const auto& b=bindings[i];const auto number=static_cast<std::uint32_t>(b.family);
      if(number<1||number>3||b.native_name!=family_name(b.family)||!b.descriptor||!b.destroy||!b.read)
        return fail("invalid individual lifecycle descriptor binding");
      for(size_t j=0;j<i;++j)if(bindings[j].descriptor==b.descriptor)
        return fail("duplicate individual lifecycle descriptor");
      const auto index=number-1;
      if(typed[index]&&(typed[index]->destroy!=b.destroy||typed[index]->read!=b.read))
        return fail("contradictory individual lifecycle typed reader");
      typed[index]=&b;++counts[index];
    }
    if(counts!=std::array<unsigned,3>{2,2,2})
      return fail("all three exact lifecycle descriptor pairs required");
    std::array<const Entry*,3> present{};
    for(const auto& entry:entries) {
      const Binding* match=nullptr;
      for(const auto& b:bindings)
        if(b.descriptor==entry.descriptor&&b.destroy==entry.destroy&&b.native_name==entry.native_name)match=&b;
      if(!match||!entry.object)return fail("unknown lifecycle descriptor/destroy/object");
      const auto index=static_cast<std::uint32_t>(match->family)-1;
      if(present[index])return fail("duplicate initialized lifecycle family");
      for(const auto* previous:present)if(previous&&previous->object==entry.object)
        return fail("aliased initialized lifecycle object");
      present[index]=&entry;
    }
    Individual result;result.origin=origin;
    for(size_t i=0;i<3;++i) {
      FamilyCapture row;row.family=static_cast<Family>(i+1);row.origin=origin;
      row.presence_known=true;row.present=present[i]!=nullptr;
      if(!held(origin,error))return false;
      std::string why;
      const bool permitted=dependencies&&dependencies(row.family,row.present,origin.generation,why);
      if(!held(origin,error))return false;
      if(!permitted) {
        row.reason=why.empty()?"class-specific writer/lifetime dependencies remain unknown":why;
      } else {
        Words fields;
        if(!held(origin,error))return false;
        const bool captured=typed[i]->read(present[i]?present[i]->object:nullptr,refs,fields,why);
        if(!held(origin,error))return false;
        if(!captured)row.reason=why.empty()?"actual typed lifecycle reader unsupported":why;
        else {
          row.outcome=row.present?Outcome::captured:Outcome::absent;
          row.words.emplace_back("present",row.present);
          for(auto& field:fields)row.words.push_back(std::move(field));
        }
      }
      result.families.push_back(std::move(row));
    }
    if(!held(origin,error))return false;
    output=std::move(result);error.clear();return true;
#if defined(__cpp_exceptions)
  }catch(...) {
    try{(void)held(origin,error);}catch(...){}
    output={};error="individual lifecycle provider/verifier/reader threw";return false;
  }
#endif
}
// Same Native census/typed readers as capture(), but separate per-family
// results. The caller's VerifyCut independently brackets EVERY provider call.
bool capture_individual(const Origin&,std::span<const ContainerRef>,const VerifyCut&,
                        const VerifyDependencies&,Individual&,std::string&);
// Defined in the SAME Native PPUThread TU as the wrapped out-of-line save()
// entry. False unless its physical lifecycle facade is actually enabled.
bool native_save_entry_gate_enabled_v1();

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
