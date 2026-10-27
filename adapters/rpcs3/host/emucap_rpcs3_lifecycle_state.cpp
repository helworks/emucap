// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/IdManager.h"
#include "Emu/Cell/lv2/sys_fs.h"
#include "Emu/Cell/lv2/sys_memory.h"
#include "emucap_rpcs3_lifecycle_state.h"
#include "emucap_rpcs3.h"
#include <algorithm>
#include <mutex>
#include <set>
#include <shared_mutex>

namespace emucap_rpcs3::lifecycle_state {
namespace {
constexpr std::array<std::string_view,3> names={"save_lv2_tag","raw_spu_cleanup","default_sys_fs_container"};
struct Registry {std::mutex mutex;std::vector<Provider> providers;bool ambiguous=false;};
Registry& registry(){static Registry value;return value;}
struct Identity {const void* descriptor;Destroy destroy;};
struct NativeFamily {Reader read=nullptr;std::vector<Identity> identities;};
using Families=std::array<NativeFamily,3>;
bool fail(std::string& error,const char* why){error=why;return false;}
bool valid_boundary(const FrozenBoundary& b,const PauseCoordinator* pause,std::string& error) {
  if(!b.generation||!b.all_writers_excluded||!b.idm_read_locked||!b.fxo_cpu_loader_lifetimes_pinned||
     !pause||pause!=emucap_rpcs3_pause_coordinator()||!pause->is_quiescent(b.generation))
    return fail(error,"lifecycle snapshot requires same-generation quiescence and pinned FXO/IDM/CPU/loader lifetimes with every writer excluded");
  return true;
}
bool bindings(Families& families,std::string& error) {
  std::vector<Provider> providers;
  {auto& reg=registry();std::lock_guard lock(reg.mutex);providers=reg.providers;}
  for(const auto provider:providers) {
    if(!provider)return fail(error,"null lifecycle native descriptor provider");
    for(const auto& binding:provider()) {
      const auto number=static_cast<std::uint32_t>(binding.family);
      if(number<1||number>3||binding.native_name!=names[number-1]||!binding.descriptor||!binding.destroy||!binding.read)
        return fail(error,"unknown/incomplete exact lifecycle native binding");
      auto& native=families[number-1];
      if(native.read&&native.read!=binding.read)return fail(error,"ambiguous lifecycle typed native reader");
      native.read=binding.read;
      for(std::size_t i=0;i<families.size();++i) for(const auto& identity:families[i].identities)
        if(identity.descriptor==binding.descriptor&&(i!=number-1||identity.destroy!=binding.destroy))
          return fail(error,"aliased lifecycle descriptor or wrong native destroy identity");
      if(std::none_of(native.identities.begin(),native.identities.end(),[&](const auto& id){return id.descriptor==binding.descriptor;}))
        native.identities.push_back({binding.descriptor,binding.destroy});
    }
  }
  for(const auto& family:families) if(!family.read||family.identities.empty())
    return fail(error,"missing compiled exact native lifecycle reader; absence is not a name-only certificate");
  return true;
}
bool capture_verified(std::span<const Entry> entries,const Families& families,const FrozenBoundary& b,
                      const PauseCoordinator* pause,std::span<const ContainerRef> refs,
                      const VerifyDependencies& verify,State& output,std::string& error) {
  if(!valid_boundary(b,pause,error))return false;
  std::array<const Entry*,3> present{};
  std::set<const void*> objects;
  for(const auto& entry:entries) {
    const auto name=std::find(names.begin(),names.end(),entry.native_name);
    if(name==names.end())return fail(error,"unknown family in selected native lifecycle census");
    const auto index=static_cast<std::size_t>(name-names.begin());
    if(present[index]||!entry.object||!objects.insert(entry.object).second)
      return fail(error,"duplicate/null/aliased initialized native lifecycle object");
    if(std::none_of(families[index].identities.begin(),families[index].identities.end(),[&](const auto& id){
      return entry.descriptor==id.descriptor&&entry.destroy==id.destroy;
    }))return fail(error,"mismatched exact lifecycle descriptor/destroy identity; name-only admission forbidden");
    present[index]=&entry;
  }
  if(!verify)return fail(error,"actual runtime/profile/compiled-cache/live-actor dependency verifier is required");
  State state;state.words={{"schema",0x4c49464543594301ull},{"version",1},{"families.count",3}};
  for(std::size_t i=0;i<names.size();++i) {
    std::string reason;
    if(!verify(static_cast<Family>(i+1),present[i]!=nullptr,b.generation,reason)) {
      error=reason.empty()?"unknown actual lifecycle runtime/profile/compiled-cache/live-actor dependency":std::move(reason);return false;
    }
    if(!valid_boundary(b,pause,error))return false;
    Words fields;
    if(!families[i].read(present[i]?present[i]->object:nullptr,refs,fields,reason)) {
      error=std::string(names[i])+": "+(reason.empty()?"native lifecycle reader failed":reason);return false;
    }
    const auto prefix=std::string(names[i])+".";
    state.words.emplace_back(prefix+"present",present[i]!=nullptr);
    for(auto& field:fields)state.words.emplace_back(prefix+field.first,field.second);
  }
  if(!valid_boundary(b,pause,error))return false;
  output=std::move(state);error.clear();return true;
}
}

void register_provider(Provider provider) {
  auto& reg=registry();std::lock_guard lock(reg.mutex);
  if(!provider||std::find(reg.providers.begin(),reg.providers.end(),provider)!=reg.providers.end())
    reg.ambiguous=true;
  else reg.providers.push_back(provider);
}
bool capture_individual(const Origin& origin,std::span<const ContainerRef> refs,const VerifyCut& held,
                        const VerifyDependencies& dependencies,Individual& output,std::string& error) {
  output={};
  if(!held){error="individual lifecycle actual cut verifier missing";return false;}
#if defined(__cpp_exceptions)
  try {
#endif
    if(!held(origin,error))return false;
    std::vector<Provider> providers;
    {auto& reg=registry();std::lock_guard lock(reg.mutex);
      if(reg.ambiguous||reg.providers.size()!=3) {
        error="three unambiguous compiled lifecycle providers required";return false;
      }
      providers=reg.providers;
    }
    std::vector<Binding> exact;
    if(!collect_individual_providers(providers,origin,held,exact,error))return false;
    std::vector<Entry> entries;
    if(!held(origin,error))return false;
    if(g_fxo->is_init())for(const auto& entry:*g_fxo) {
      const bool selected=std::any_of(exact.begin(),exact.end(),[&](const auto& b) {
        return b.native_name==entry.first.name||b.descriptor==std::addressof(entry.first);
      });
      if(selected)entries.push_back({entry.first.name,std::addressof(entry.first),entry.first.destroy,entry.second});
    }
    if(!held(origin,error))return false;
    return project_individual(entries,exact,origin,refs,held,dependencies,output,error);
#if defined(__cpp_exceptions)
  }catch(...) {
    try{(void)held(origin,error);}catch(...){}
    output={};error="individual lifecycle Native census/provider threw";return false;
  }
#endif
}
bool capture_entries(std::span<const Entry> entries,const FrozenBoundary& b,std::span<const ContainerRef> refs,
                     const VerifyDependencies& verify,State& output,std::string& error) {
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!valid_boundary(b,pause,error))return false;
  Families families;if(!bindings(families,error))return false;
  return capture_verified(entries,families,b,pause,refs,verify,output,error);
}
bool capture(const FrozenBoundary& b,std::span<const ContainerRef> refs,const VerifyDependencies& verify,State& output,std::string& error) {
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!valid_boundary(b,pause,error))return false;
  Families families;if(!bindings(families,error))return false;
  std::vector<Entry> entries;
  if(g_fxo->is_init()) for(const auto& entry:*g_fxo) {
    bool selected=std::find(names.begin(),names.end(),entry.first.name)!=names.end();
    for(const auto& family:families) for(const auto& identity:family.identities)
      selected|=identity.descriptor==std::addressof(entry.first);
    if(selected)entries.push_back({entry.first.name,std::addressof(entry.first),entry.first.destroy,entry.second});
  }
  return capture_verified(entries,families,b,pause,refs,verify,output,error);
}
namespace detail {
bool read_default_container(const void* object,std::span<const ContainerRef> refs,Words& output,std::string& error) {
  if(!object){output.clear();error.clear();return true;}
  const auto& source=*static_cast<const ::default_sys_fs_container*>(object);
  std::shared_lock lock(const_cast<::shared_mutex&>(source.mutex),std::try_to_lock);
  if(!lock.owns_lock())return fail(error,"native default IO container mutex is busy");
  std::set<const ::lv2_memory_container*> addresses;std::set<std::uint32_t> ids;
  for(const auto& ref:refs) {
    if(!ref.object||!ref.guest_id||ref.guest_id==0xffffffffu||!addresses.insert(ref.object).second||!ids.insert(ref.guest_id).second)
      return fail(error,"null/zero/invalid/duplicate/aliased borrowed native IDM container reference");
    if(static_cast<std::uint32_t>(ref.object->id)!=ref.guest_id)
      return fail(error,"borrowed actual native memory container ID mismatch");
  }
  if(source.id&&!ids.contains(source.id))return fail(error,"unknown default IO memory container guest ID");
  Words fields={{"id",source.id},{"cap",source.cap},{"used",source.used}};
  output=std::move(fields);error.clear();return true;
}
} // namespace detail
} // namespace emucap_rpcs3::lifecycle_state
