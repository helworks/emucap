// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/IdManager.h"
#include "Emu/Cell/SPURecompiler.h"
#include "Emu/Cell/lv2/sys_spu.h"
#include "emucap_rpcs3_spu_compiler_idle.h"
#include "emucap_rpcs3.h"
#include "util/sysinfo.hpp"
#include <cstdlib>
#include <iostream>
#include <shared_mutex>
#include <unistd.h>

namespace i=emucap_rpcs3::spu_compiler_idle;
namespace {
unsigned checks=0,file_calls=0;
emucap_rpcs3::PauseCoordinator* pause_coordinator=nullptr;
i::ProfileReceipt receipt{11,123,0,0,false,false,false,false};
bool provider_ready=false;
bool publish_on_second_read=false;unsigned provider_reads=0;
std::uint32_t base_state=3;std::uint64_t base_handle=1;bool base_task=false;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}
bool birth_reader(i::ProfileReceipt& out,std::string& error){
  if(!provider_ready){error="fixture has no pre-FXO Core seal";return false;}
  if(publish_on_second_read&&++provider_reads==2)i::publication();
  out=receipt;return true;
}
i::ProfileReceipt config(){auto p=receipt;p.epoch=p.semantic_profile_id=0;return p;}
std::uint64_t value(const i::State& out,const char* key){
  for(const auto& w:out.words)if(w.first==key)return w.second;
  check(false,key);return 0;
}
struct FileTrap final:fs::file_base {
  bool trunc(u64) override{++file_calls;check(false,"file trunc called");return false;}
  u64 read(void*,u64) override{++file_calls;check(false,"file read called");return 0;}
  u64 read_at(u64,void*,u64) override{++file_calls;check(false,"file read_at called");return 0;}
  u64 write(const void*,u64) override{++file_calls;check(false,"file write called");return 0;}
  u64 seek(s64,fs::seek_mode) override{++file_calls;check(false,"file seek called");return 0;}
  u64 size() override{++file_calls;check(false,"file size called");return 0;}
};
// Actual SDK base fields; test-only constructor/destructor never start/join an
// OS thread. This models SDK guard states, NOT a LIVE spu_llvm completion.
struct BaseFixture:thread_base {BaseFixture():thread_base(nullptr,"SDK-only") {}};
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return pause_coordinator;}
namespace logs {registerer::registerer(channel&) {}}
namespace utils {u64 _get_main_tid(){return static_cast<u64>(getpid());}}
namespace fmt {[[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}}
void atomic_wait_engine::notify_one(const void*){check(false,"native notify/wake called");}
namespace id_manager {shared_mutex g_mutex;}
DECLARE(spu_thread::g_raw_spu_ctr){};
DECLARE(spu_thread::g_raw_spu_id){};
DECLARE(spu_thread::g_spu_work_count){};
thread_base::thread_base(native_entry entry,std::string) noexcept:entry_point(entry){
  m_sync=base_state;m_thread=base_handle;if(base_task)m_taskq=make_single<thread_future>();
}
thread_base::~thread_base() noexcept {}
bool thread_base::join(bool) const{check(false,"native join called");return false;}
void thread_base::notify(){check(false,"native wake called");}
namespace fs {
file_base::~file_base()=default;
[[noreturn]] stat_t file_base::get_stat(){std::abort();}
void file_base::sync(){check(false,"file sync called");}
native_handle file_base::get_handle(){check(false,"file handle queried");return {};}
file_id file_base::get_id(){check(false,"file identity queried");return {};}
u64 file_base::write_gather(const iovec_clone*,u64){check(false,"file write_gather called");return 0;}
}
// Fixture definitions preserve the real SDK cache class/fields. No path is
// opened and no cache initialize/get/add/destructor service is executed.
spu_cache::spu_cache(const std::string&):m_file(std::make_unique<FileTrap>()){i::NativeAccess::cache_born(*this);}
spu_cache::~spu_cache(){i::retire(i::Kind::cache,this);}
i::ProfileReceipt i::NativeAccess::current_config(){return config();}
void i::NativeAccess::cache_born(const ::spu_cache& cache) noexcept{i::born(i::Kind::cache,&cache,config(),bool(cache));}

int main(){
  emucap_rpcs3::PauseCoordinator coordinator;pause_coordinator=&coordinator;
  const auto gen=coordinator.request_pause();check(coordinator.wait_until_quiescent(gen),"actual pause generation");
  std::shared_lock lease(id_manager::g_mutex,std::try_to_lock);check(lease.owns_lock(),"genuine borrowed native IDM lease");
  i::FrozenBoundary b{gen,true,true,true};
  // Born before the authoritative provider: never retroactively admissible.
  spu_cache unknown_birth;
  i::register_profile_reader(&birth_reader);provider_ready=true;
  spu_cache cache;
  lf_queue<std::pair<const u64,spu_item*>> registered;
  int worker_owner=0;
  i::born(i::Kind::llvm_worker,&worker_owner,config());
  i::early_return(&worker_owner,config());
  BaseFixture base;
  id_manager::id_map<named_thread<spu_thread>> actors;
  id_manager::id_map<lv2_spu_group> groups;
  auto view=[&](){
    i::View v;v.current=config();v.cache=i::NativeAccess::read_cache(&cache);
    const auto s=i::NativeAccess::read_base(base);
    v.worker={&worker_owner,true,s.launched,s.finished,!bool(registered),true,s.tasks_empty};
    v.spu_refs_empty=i::NativeAccess::actor_refs_empty(&actors);
    v.spu_refs_empty&=i::NativeAccess::actor_refs_empty(&groups);
    v.raw_ids_empty=spu_thread::g_raw_spu_ctr.load()==0;
    for(const auto& id:spu_thread::g_raw_spu_id)v.raw_ids_empty&=id.load()==0;
    v.spu_work_empty=spu_thread::g_spu_work_count.load()==0;
    return v;
  };
  i::State baseline,out;std::string error;
  auto capture=[&](i::State& state){return i::project(view(),b,state,error);};
  check(capture(baseline),"SDK-only idle contract with pre-birth fixture seal");
  check(value(baseline,"spu_cache.collect_funcs_to_precompile")==1,"actual native collection bool retained");
  check(capture(out)&&out==baseline,"repeat native SDK idle snapshot");
  cache.collect_funcs_to_precompile=false;check(capture(out)&&out!=baseline,"false collection bool retained");cache.collect_funcs_to_precompile=true;
  auto v=view();v.cache={};check(i::project(v,b,out,error)&&out!=baseline,"cache presence distinct");
  v=view();v.worker={};check(i::project(v,b,out,error)&&out!=baseline,"worker presence distinct");
  out=baseline;
  auto rejected=[&](bool ok,const char* why){check(!ok&&!error.empty()&&out==baseline,why);};
  v=view();v.cache=i::NativeAccess::read_cache(&unknown_birth);
  rejected(i::project(v,b,out,error),"current false cannot upgrade an unknown cache birth");
  int no_birth=0;v=view();v.worker.owner=&no_birth;
  rejected(i::project(v,b,out,error),"worker without native ctor record rejected");
  int no_return=0;i::born(i::Kind::llvm_worker,&no_return,config());v=view();v.worker.owner=&no_return;
  rejected(i::project(v,b,out,error),"finished alone does not prove native first return");
  i::early_return(&no_return,config());i::nonidle_worker(&no_return);
  rejected(i::project(v,b,out,error),"later nonidle route cannot regain idle admission");
  provider_ready=false;rejected(capture(out),"unknown/unimplemented Core birth getter rejected");provider_ready=true;
  ++receipt.epoch;rejected(capture(out),"different FXO birth epoch rejected");--receipt.epoch;
  ++receipt.semantic_profile_id;rejected(capture(out),"different semantic profile ID rejected");--receipt.semantic_profile_id;
  for(auto field:{&i::ProfileReceipt::llvm_precompilation,&i::ProfileReceipt::ppu_prof,&i::ProfileReceipt::spu_prof,&i::ProfileReceipt::spu_debug}){
    receipt.*field=true;rejected(capture(out),"unsupported birth profile flag rejected");receipt.*field=false;
  }
  receipt.spu_decoder=3;rejected(capture(out),"LLVM SPU profile rejected");receipt.spu_decoder=0;
  receipt.ppu_decoder=1;rejected(capture(out),"PPU compiler cache ownership route rejected");receipt.ppu_decoder=0;
  v=view();v.current.llvm_precompilation=true;rejected(i::project(v,b,out,error),"changed actual native config rejected");
  cache.precompile_funcs.push<false>(spu_cache::precompile_data_t{0x100,{1,2,3},{0,2}});
  rejected(capture(out),"actual precompile payload queue rejected without pop");
  check(cache.precompile_funcs.observe()!=nullptr,"rejection leaves real queue payload intact");
  // Fixture teardown/replacement is outside capture; the observer never clears.
  cache.precompile_funcs=decltype(cache.precompile_funcs){};
  registered.push<false>(17,nullptr);rejected(capture(out),"actual registered compiler queue rejected");
  check(registered.observe()!=nullptr,"registered payload is not consumed");registered=decltype(registered){};
  v=view();v.worker.workers_null=false;rejected(i::project(v,b,out,error),"any retained native worker/group ref rejected");
  for(auto state:{thread_state::created,thread_state::aborting,thread_state::errored}){
    base_state=static_cast<std::uint32_t>(state);BaseFixture running;auto s=i::NativeAccess::read_base(running);
    v=view();v.worker.finished=s.finished;rejected(i::project(v,b,out,error),"actual SDK nonfinished states rejected");
  }
  base_state=3;base_handle=0;{BaseFixture standby;auto s=i::NativeAccess::read_base(standby);v=view();v.worker.launched=s.launched;
    rejected(i::project(v,b,out,error),"native standby finished flag is insufficient");}base_handle=1;
  base_task=true;{BaseFixture tasks;auto s=i::NativeAccess::read_base(tasks);v=view();v.worker.tasks_empty=s.tasks_empty;
    rejected(i::project(v,b,out,error),"actual inherited task queue ref rejected");check(!s.tasks_empty,"no native task drain performed");}base_task=false;
  actors.vec_keys.back()=id_manager::id_key(0x02000001,0x02000000);
  rejected(capture(out),"last actual native reserved SPU actor slot rejects");actors.vec_keys.back()={};
  groups.vec_keys.back()=id_manager::id_key(0x04000001,0x04000000);
  rejected(capture(out),"actual retained/reserved SPU group reference domain rejects");groups.vec_keys.back()={};
  spu_thread::g_raw_spu_ctr=1;rejected(capture(out),"actual raw-SPU count rejects");spu_thread::g_raw_spu_ctr=0;
  spu_thread::g_raw_spu_id[4]=1;rejected(capture(out),"last actual raw-SPU ID rejects");spu_thread::g_raw_spu_id[4]=0;
  spu_thread::g_spu_work_count=1;rejected(capture(out),"actual outstanding SPU work rejects");spu_thread::g_spu_work_count=0;
  {spu_cache live_file("fixture-only-no-open");v=view();v.cache=i::NativeAccess::read_cache(&live_file);
    rejected(i::project(v,b,out,error),"actual live native file rejects without I/O");
    rejected(capture(out),"live file retained outside observed FXO also rejects");check(file_calls==0,"no file stat/read/seek/write/close from capture");}
  check(capture(out)&&out==baseline,"retired fixture file cannot leave a stale birth record");
  {i::WorkScope work;rejected(capture(out),"in-flight detached cache operation rejects");}
  check(capture(out)&&out==baseline,"completed no-publication SDK work releases metadata lease");
  auto bad=b;bad.all_writers_excluded=false;rejected(i::project(view(),bad,out,error),"all compiler/CPU/loader/aux writers excluded");
  bad=b;bad.idm_read_locked=false;rejected(i::project(view(),bad,out,error),"borrowed native IDM lease required");
  bad=b;bad.fxo_cpu_loader_aux_lifetimes_pinned=false;rejected(i::project(view(),bad,out,error),"all native lifetimes pinned");
  bad=b;++bad.generation;rejected(i::project(view(),bad,out,error),"actual generation must match");
  check(coordinator.resume(gen),"resume actual pause");rejected(capture(out),"resumed pause rejected");
  b.generation=coordinator.request_pause();check(capture(out)&&out==baseline,"generation is validation, not guest state");
  publish_on_second_read=true;provider_reads=0;
  rejected(capture(out),"publication during final receipt check preserves failed output atomically");
  check(provider_reads>=2,"publication fault injection reached final receipt read");publish_on_second_read=false;
  rejected(capture(out),"ever-published work cannot become idle by clearing queues");
  std::cout<<"rpcs3_spu_compiler_idle SDK-only: "<<checks<<" checks PASS; LIVE Core birth getter remains unproved\n";
}
