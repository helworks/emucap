// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
class spu_cache;
struct spu_llvm;
class thread_base;
template<class Context> class named_thread;

namespace emucap_rpcs3::spu_compiler_idle {
struct ProfileReceipt {
  std::uint64_t epoch=0,semantic_profile_id=0;
  std::uint32_t ppu_decoder=~0u,spu_decoder=~0u;
  bool llvm_precompilation=true,ppu_prof=true,spu_prof=true,spu_debug=true;
  bool operator==(const ProfileReceipt&) const=default;
};
// REQUIRED trusted Core getter. Core installs the immutable receipt at the
// actual post-config/pre-FXO-init seam, BEFORE ANY candidate constructor.
// This is NOT a sampler of current config, environment or profile names.
// Missing/ambiguous provider, absent birth record and late registration reject.
using ProfileReader=bool(*)(ProfileReceipt&,std::string&);
void register_profile_reader(ProfileReader);
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool all_writers_excluded=false,idm_read_locked=false,fxo_cpu_loader_aux_lifetimes_pinned=false;
};
struct State {std::vector<std::pair<std::string,std::uint64_t>> words;bool operator==(const State&) const=default;};
enum class Kind : std::uint32_t {cache=1,llvm_worker=2};
struct BaseView {bool launched=false,finished=false,tasks_empty=false;};
struct CacheView {const void* owner=nullptr;bool present=false,file_invalid=false,queue_empty=false,collect=false;};
struct WorkerView {const void* owner=nullptr;bool present=false,launched=false,finished=false,registered_empty=false,workers_null=false,tasks_empty=false;};
struct View {
  ProfileReceipt current;
  CacheView cache;
  WorkerView worker;
  bool spu_refs_empty=false,raw_ids_empty=false,spu_work_empty=false;
};

// Called only by defining-TU ctor/first-return instrumentation. Unknown birth
// is permanently unknown for this object; current-false cannot upgrade it.
// Addresses are non-owning lookup keys only, never hashed into the witness.
void born(Kind,const void*,const ProfileReceipt& actual_config,bool live_file=false) noexcept;
void early_return(const void*,const ProfileReceipt& actual_config) noexcept;
void nonidle_worker(const void*) noexcept;
void retire(Kind,const void*) noexcept;
void publication() noexcept;
class WorkScope {
public:
  WorkScope() noexcept;
  ~WorkScope() noexcept;
  WorkScope(const WorkScope&)=delete;
  WorkScope& operator=(const WorkScope&)=delete;
};

struct NativeAccess {
  static ProfileReceipt current_config();
  static void cache_born(const ::spu_cache&) noexcept;
  static void worker_born(const ::spu_llvm&) noexcept;
  static void worker_early_return(const ::spu_llvm&) noexcept;
  static BaseView read_base(const ::thread_base&);
  static CacheView read_cache(const ::spu_cache*);
  static WorkerView read_worker(const ::named_thread<::spu_llvm>*);
  template<class Context> static const ::thread_base& base(const ::named_thread<Context>& worker) {
    return static_cast<const ::thread_base&>(worker);
  }
  template<class Map> static bool actor_refs_empty(const Map* map) {
    if(!map)return true;
    if(map->highest_index>map->vec_keys.size())return false;
    for(std::size_t i=0;i<map->vec_keys.size();++i)
      if(map->vec_data[i].observe()||bool(map->private_copy[i])||map->vec_keys[i].type()!=~0u)return false;
    return true;
  }
};
bool valid_boundary(const FrozenBoundary&,std::string&);
// project is the isolated native-view contract; production capture derives
// every value from the actual typed initialized FXOs/IDM/raw globals.
bool project(const View&,const FrozenBoundary&,State&,std::string&);
// Read-only two-family IDLE receipt only. Caller pins every relevant lifetime,
// retains the actual IDM read lease and excludes ALL CPU/loader/aux/compiler,
// configuration and creation/destruction writers through return. No file I/O,
// queue pop, join, wake, clear, constructor/destructor or native service call.
// Core receipt must prove the selected static PPU/SPU, no-precompilation profile
// immutable from before birth; SDK checks alone NEVER prove a LIVE profile.
// Active/retained refs, payloads, files, workers, work or publications reject.
// Generation, receipt IDs, pointer/handle values and padding are not serialized.
bool capture(const FrozenBoundary&,State&,std::string&);
} // namespace emucap_rpcs3::spu_compiler_idle
