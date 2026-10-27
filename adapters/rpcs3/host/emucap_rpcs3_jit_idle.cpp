// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_jit_idle.h"
#include "emucap_rpcs3.h"
#include <map>
#include <mutex>
namespace emucap_rpcs3::jit_idle {
namespace {
struct Record {Family family;bool static_birth;Identities identities;};
struct Registry {std::mutex mutex;std::map<const void*,Record> births;std::map<Family,Identities> types;bool ever_used=false;std::uint64_t active=0;};
Registry& registry(){
  // Native FXO destructors may call retired() during static teardown. Keep
  // bookkeeping alive for process lifetime; never resurrect a destroyed mutex.
  static Registry* value=new Registry;return *value;
}
bool fail(std::string& error,const char* why){error=why;return false;}
std::string_view name(Family f){return f==Family::allocator?"jit_core_allocator":"(anonymous namespace)::jit_module_manager";}
bool same(const Identities& a,const Identities& b){for(std::size_t i=0;i<2;++i)if(a[i].name!=b[i].name||a[i].descriptor!=b[i].descriptor||a[i].destroy!=b[i].destroy)return false;return true;}
bool identity(Family family,const Identities& ids,std::string& error){
  for(const auto& id:ids)if(id.name!=name(family)||!id.descriptor||!id.destroy)return fail(error,"unknown/mismatched exact native JIT descriptor identity");
  if(ids[0].descriptor==ids[1].descriptor||ids[0].destroy!=ids[1].destroy)return fail(error,"duplicate/contradictory native JIT descriptor pair");
  return true;
}
void word(State& state,std::string key,std::uint64_t value){state.words.emplace_back(std::move(key),value);}
bool history(std::string& error){auto& reg=registry();std::lock_guard lock(reg.mutex);return (!reg.ever_used&&!reg.active)||fail(error,"compiler/scan/teardown/consumer activity makes idle-only JIT state unsupported");}
}
bool born(Family family,const void* owner,bool actual_static,const Identities& ids,std::string& error){
  if(!owner||!identity(family,ids,error))return false;
  auto& reg=registry();std::lock_guard lock(reg.mutex);
  if(reg.births.erase(owner))return fail(error,"native JIT owner has duplicate constructor registration");
  const auto type=reg.types.find(family);
  if(type!=reg.types.end()&&!same(type->second,ids))return fail(error,"native JIT family descriptor changed");
  for(const auto& pair:reg.types)if(pair.first!=family)for(const auto& a:pair.second)for(const auto& b:ids)
    if(a.descriptor==b.descriptor)return fail(error,"native JIT descriptor bound to multiple families");
  reg.types.try_emplace(family,ids);reg.births.emplace(owner,Record{family,actual_static,ids});error.clear();return true;
}
void retired(Family family,const void* owner){auto& reg=registry();std::lock_guard lock(reg.mutex);const auto p=reg.births.find(owner);if(p!=reg.births.end()&&p->second.family==family)reg.births.erase(p);}
void used(Family,const void*){auto& reg=registry();std::lock_guard lock(reg.mutex);reg.ever_used=true;}
ActivityScope::ActivityScope(Activity){auto& reg=registry();std::lock_guard lock(reg.mutex);reg.ever_used=true;++reg.active;}
ActivityScope::~ActivityScope(){auto& reg=registry();std::lock_guard lock(reg.mutex);if(reg.active)--reg.active;}
bool valid_boundary(const FrozenBoundary& b,std::string& error){
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!b.external_lifetime_lease||!b.static_profile_since_birth||!pause||!pause->is_quiescent(b.generation))
    return fail(error,"idle JIT requires actual generation plus independent static-from-birth loader/compiler/profile/code/FXO/teardown lifetime lease");
  return true;
}
bool eligible(Family family,const void* owner,const Identities& ids,std::string& error){
  if(!identity(family,ids,error))return false;
  auto& reg=registry();std::lock_guard lock(reg.mutex);const auto p=reg.births.find(owner);
  if(reg.ever_used||reg.active)return fail(error,"native compiler/scan/teardown/consumer history is not idle");
  if(!owner||p==reg.births.end()||p->second.family!=family||!p->second.static_birth||!same(p->second.identities,ids))
    return fail(error,"native JIT object lacks exact static-from-birth constructor/lifetime identity");
  return true;
}
bool project(const View& v,const FrozenBoundary& b,State& output,std::string& error){
  if(!valid_boundary(b,error)||!history(error))return false;
  if(!v.current_static)return fail(error,"idle JIT requires the actual current static PPU decoder");
  if(v.allocator_present){if(!eligible(Family::allocator,v.allocator,v.allocator_id,error))return false;}
  else if(v.allocator)return fail(error,"absent JIT allocator has an object reference");
  if(v.manager_present){
    if(!eligible(Family::manager,v.manager,v.manager_id,error))return false;
    if(v.bucket_sizes.size()!=256)return fail(error,"all 256 native JIT bucket maps required");
    for(auto size:v.bucket_sizes)if(size)return fail(error,"nonempty JIT map retains unmodeled compiler/code/resolver state");
  }else if(v.manager||!v.bucket_sizes.empty())return fail(error,"absent JIT manager carries native state");
  State state;word(state,"schema",0x4a495449444c4501ull);word(state,"allocator.present",v.allocator_present);word(state,"manager.present",v.manager_present);
  if(v.manager_present){word(state,"manager.buckets",v.bucket_sizes.size());for(std::size_t i=0;i<v.bucket_sizes.size();++i)word(state,"manager.bucket."+std::to_string(i)+".entries",v.bucket_sizes[i]);}
  if(!valid_boundary(b,error)||!history(error))return false;
  output=std::move(state);error.clear();return true;
}
}
