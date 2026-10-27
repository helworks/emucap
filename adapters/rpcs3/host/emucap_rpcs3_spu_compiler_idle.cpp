// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Utilities/Thread.h"
#include "Emu/Cell/SPURecompiler.h"
#include "emucap_rpcs3_spu_compiler_idle.h"
#include "emucap_rpcs3.h"
#include "Emu/system_config_types.h"
#include <functional>
#include <map>
#include <mutex>

namespace emucap_rpcs3::spu_compiler_idle {
namespace {
struct Key {Kind kind;const void* owner;};
struct Less {bool operator()(const Key& a,const Key& b) const {
  if(a.kind!=b.kind)return a.kind<b.kind;
  return std::less<const void*>{}(a.owner,b.owner);
}};
struct Birth {ProfileReceipt receipt;bool valid=false,returned=false,nonidle=false,live_file=false;};
struct Registry {
  std::mutex mutex;ProfileReader reader=nullptr;bool ambiguous=false,published=false;
  std::uint64_t active=0,revision=0;std::map<Key,Birth,Less> owners;
};
// Cache retirement can run during native static teardown. Metadata owns no
// native references and intentionally outlives native FXO destruction.
Registry& registry(){static auto* value=new Registry;return *value;}
bool fail(std::string& error,const char* why){error=why;return false;}
bool same_config(const ProfileReceipt& a,const ProfileReceipt& b) {
  return a.ppu_decoder==b.ppu_decoder&&a.spu_decoder==b.spu_decoder&&a.llvm_precompilation==b.llvm_precompilation&&
         a.ppu_prof==b.ppu_prof&&a.spu_prof==b.spu_prof&&a.spu_debug==b.spu_debug;
}
bool supported(const ProfileReceipt& p) {
  return p.epoch&&p.semantic_profile_id&&p.ppu_decoder==static_cast<std::uint32_t>(ppu_decoder_type::_static)&&
         p.spu_decoder==static_cast<std::uint32_t>(spu_decoder_type::_static)&&
         !p.llvm_precompilation&&!p.ppu_prof&&!p.spu_prof&&!p.spu_debug;
}
bool receipt(ProfileReceipt& out,std::string& error) {
  ProfileReader reader;bool ambiguous;
  {auto& r=registry();std::lock_guard lock(r.mutex);reader=r.reader;ambiguous=r.ambiguous;}
  if(!reader||ambiguous)return fail(error,"UNKNOWN trusted post-config/pre-FXO birth provider; current flags are insufficient");
  std::string reason;
  if(!reader(out,reason)) {error=reason.empty()?"UNKNOWN immutable Core birth receipt":std::move(reason);return false;}
  if(!supported(out))return fail(error,"unsupported immutable birth profile: static PPU/SPU, no precompilation/profiling/debug required");
  return true;
}
}

void register_profile_reader(ProfileReader reader) {
  auto& r=registry();std::lock_guard lock(r.mutex);
  if(!reader)return;
  if(r.reader&&r.reader!=reader){r.ambiguous=true;++r.revision;}
  else if(r.reader!=reader){r.reader=reader;++r.revision;}
}
void born(Kind kind,const void* owner,const ProfileReceipt& current,bool live_file) noexcept {
  ProfileReceipt p;std::string error;
  const bool valid=owner&&receipt(p,error)&&same_config(p,current);
  auto& r=registry();std::lock_guard lock(r.mutex);
  r.owners[{kind,owner}]={p,valid,false,false,live_file};
  ++r.revision;
}
void early_return(const void* owner,const ProfileReceipt& current) noexcept {
  ProfileReceipt p;std::string error;const bool valid=receipt(p,error)&&same_config(p,current);
  auto& r=registry();std::lock_guard lock(r.mutex);
  const auto it=r.owners.find({Kind::llvm_worker,owner});
  if(it==r.owners.end())return;
  auto& birth=it->second;
  if(!valid||!birth.valid||birth.nonidle||birth.receipt!=p){birth.valid=false;++r.revision;return;}
  birth.returned=true;++r.revision;
}
void nonidle_worker(const void* owner) noexcept {
  auto& r=registry();std::lock_guard lock(r.mutex);
  auto& birth=r.owners[{Kind::llvm_worker,owner}];birth.valid=false;birth.returned=false;birth.nonidle=true;
  ++r.revision;
}
void retire(Kind kind,const void* owner) noexcept {auto& r=registry();std::lock_guard lock(r.mutex);if(r.owners.erase({kind,owner}))++r.revision;}
void publication() noexcept {auto& r=registry();std::lock_guard lock(r.mutex);r.published=true;++r.revision;}
WorkScope::WorkScope() noexcept {auto& r=registry();std::lock_guard lock(r.mutex);++r.active;++r.revision;}
WorkScope::~WorkScope() noexcept {auto& r=registry();std::lock_guard lock(r.mutex);if(r.active)--r.active;else r.published=true;++r.revision;}

bool valid_boundary(const FrozenBoundary& b,std::string& error) {
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!b.idm_read_locked||!b.fxo_cpu_loader_aux_lifetimes_pinned||
     !pause||!pause->is_quiescent(b.generation))
    return fail(error,"idle compiler capture requires actual frozen generation and pinned FXO/IDM/CPU/loader/aux lifetimes with all writers excluded");
  return true;
}
BaseView NativeAccess::read_base(const ::thread_base& base) {
  return {base.m_thread.load()!=0,
    (base.m_sync.load()&static_cast<std::uint32_t>(thread_state::mask))==static_cast<std::uint32_t>(thread_state::finished),
    base.m_taskq.observe()==nullptr};
}
CacheView NativeAccess::read_cache(const ::spu_cache* cache) {
  if(!cache)return {};
  return {cache,true,!bool(*cache),!bool(cache->precompile_funcs),cache->collect_funcs_to_precompile};
}

bool project(const View& view,const FrozenBoundary& b,State& output,std::string& error) {
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!valid_boundary(b,error))return false;
  ProfileReceipt p;if(!receipt(p,error))return false;
  if(!same_config(p,view.current))return fail(error,"actual native config differs from immutable birth seal");
  if(!view.spu_refs_empty||!view.raw_ids_empty||!view.spu_work_empty)
    return fail(error,"unsupported live/reserved/retained SPU/raw actor or outstanding work");
  if(view.cache.present!=bool(view.cache.owner)||view.worker.present!=bool(view.worker.owner))
    return fail(error,"inconsistent native idle FXO presence/lifetime");
  if(view.cache.present&&(!view.cache.file_invalid||!view.cache.queue_empty))
    return fail(error,"unsupported live spu_cache file or queued precompile payload");
  if(view.worker.present&&(!view.worker.launched||!view.worker.finished||!view.worker.registered_empty||
      !view.worker.workers_null||!view.worker.tasks_empty))
    return fail(error,"unsupported standby/running compiler worker, queue, retained worker ref or inherited task");
  std::uint64_t revision=0;
  {
    auto& r=registry();std::lock_guard lock(r.mutex);
    if(r.active||r.published)return fail(error,"unsupported active/detached cache work or SPU compiler publication history");
    for(const auto& [key,birth]:r.owners)
      if(key.kind==Kind::cache&&birth.live_file)return fail(error,"unsupported retained live cache file outside observed FXO");
    auto known=[&](Kind kind,const void* owner,bool returned){
      if(!owner)return true;
      const auto it=r.owners.find({kind,owner});
      return it!=r.owners.end()&&it->second.valid&&!it->second.nonidle&&it->second.receipt==p&&(!returned||it->second.returned);
    };
    if(!known(Kind::cache,view.cache.owner,false)||!known(Kind::llvm_worker,view.worker.owner,true))
      return fail(error,"unknown/stale native constructor or actual first-return proof; no retroactive current-false admission");
    revision=r.revision;
  }
  State state;state.words={{"schema",0x53505549444c4501ull},{"version",1},
    {"spu_cache.present",view.cache.present},{"spu_cache.collect_funcs_to_precompile",view.cache.present&&view.cache.collect},
    {"spu_llvm.present",view.worker.present},{"spu_llvm.finished",view.worker.present&&view.worker.finished},
    {"spu_llvm.first_return_verified",view.worker.present}};
  ProfileReceipt after;
  if(!receipt(after,error)||after!=p||pause!=emucap_rpcs3_pause_coordinator()||!valid_boundary(b,error)) {
    if(error.empty())error="Core birth receipt or actual frozen generation changed during idle capture";return false;
  }
  {auto& r=registry();std::lock_guard lock(r.mutex);
    if(r.revision!=revision||r.active||r.published)return fail(error,"compiler birth/work/publication ledger changed before publication");}
  output=std::move(state);error.clear();return true;
}
}
