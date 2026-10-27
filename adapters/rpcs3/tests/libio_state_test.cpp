// SPDX-License-Identifier: GPL-2.0-or-later
// Included after the verbatim native hidden type and defining-TU observer.
#include "emucap_rpcs3_libio_state.h"
#include "emucap_rpcs3.h"
#include "util/sysinfo.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <unistd.h>

namespace l=emucap_rpcs3::libio_state;
namespace {
unsigned checks=0,resume_after_queries=0;
std::uint64_t resume_generation=0;
emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why) {
  ++checks;
  if(!ok) { std::cerr<<"FAIL "<<why<<'\n';std::exit(1); }
}
std::uint64_t value(const l::State& state,const char* key) {
  const auto it=std::find_if(state.words.begin(),state.words.end(),
      [key](const auto& word){return word.first==key;});
  check(it!=state.words.end(),key);return it->second;
}
// Opaque typed addresses exercise IDM reference lookup without running CPUs.
// Production callers supply actual enumerated PPU objects and their guest IDs.
struct PpuToken {
  alignas(std::max_align_t) std::byte storage[16]{};
  const ppu_thread* get() const { return reinterpret_cast<const ppu_thread*>(storage); }
};
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator() {
  if(coordinator&&resume_after_queries&&--resume_after_queries==0)
    coordinator->resume(resume_generation);
  return coordinator;
}
// Keep genuine native shared_mutex code. Diagnostics and OS notifications
// are unreachable in these try-lock fixtures and trap unexpected use.
namespace logs {registerer::registerer(channel&) {}}
namespace fmt {
[[noreturn]] void raw_range_error(std::source_location,usz,usz) { std::abort(); }
[[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz) { std::abort(); }
}
namespace utils {u64 _get_main_tid() {return static_cast<u64>(getpid());}}
void atomic_wait_engine::notify_one(const void*) { check(false,"unexpected native OS notification"); }

int main() {
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;
  const auto generation=pause.request_pause();
  check(pause.wait_until_quiescent(generation),"real frozen generation");
  l::FrozenBoundary boundary{generation,true,true,true};
  libio_sys_config config;
  PpuToken ppu1,ppu2,relocated_ppu;
  id_manager::g_id=0x8d000011;
  lv2_event_queue queue1(SYS_SYNC_PRIORITY,SYS_PPU_QUEUE,32,0,0);
  id_manager::g_id=0x8d000022;
  lv2_event_queue queue2(SYS_SYNC_PRIORITY,SYS_PPU_QUEUE,32,0,0);
  id_manager::g_id=0x8d000011;
  lv2_event_queue relocated_queue(SYS_SYNC_PRIORITY,SYS_PPU_QUEUE,32,0,0);
  std::vector<l::PpuRef> ppus{{ppu1.get(),0x01000011},{ppu2.get(),0x01000022}};
  std::vector<l::QueueRef> queues{{&queue1,0x8d000011},{&queue2,0x8d000022}};
  l::State empty,baseline,out;
  std::string error="stale error";
  auto capture=[&](l::State& state) {return l::capture(&config,ppus,queues,boundary,state,error);};
  check(capture(empty)&&error.empty(),"actual default native libio state");
  check(empty.words.size()==6&&value(empty,"present")==1&&value(empty,"init_ctr")==0&&
        value(empty,"ppu_id")==0&&value(empty,"queue_id")==0,"all default native configuration fields");
  check(l::capture(nullptr,{}, {},boundary,out,error)&&out!=empty,"absent FXO differs from initialized default");
  check(value(out,"present")==0,"explicit absent FXO flag");

  config.init_ctr=1;config.ppu_id=0x01000011;config.queue_id=0x8d000011;
  check(capture(baseline),"active configuration with known typed links");
  check(baseline.words.size()==6&&value(baseline,"init_ctr")==1&&
        value(baseline,"ppu_id")==0x01000011&&value(baseline,"queue_id")==0x8d000011,
        "complete actual native counter and links");
  check(capture(out)&&out==baseline,"repeated native capture stable");
  config.init_ctr=2;
  check(capture(out)&&out!=baseline,"native reference counter retained");
  config.init_ctr=std::numeric_limits<std::int32_t>::min();
  check(capture(out)&&value(out,"init_ctr")==0x80000000u,"complete signed counter bit pattern");
  config.init_ctr=1;config.ppu_id=0x01000022;
  check(capture(out)&&out!=baseline,"PPU link retained");
  config.ppu_id=0x01000011;config.queue_id=0x8d000022;
  check(capture(out)&&out!=baseline,"queue link retained");
  config.queue_id=0x8d000011;
  ppus[0].object=relocated_ppu.get();queues[0].object=&relocated_queue;
  std::reverse(ppus.begin(),ppus.end());std::reverse(queues.begin(),queues.end());
  check(capture(out)&&out==baseline,"PPU/queue relocation and enumeration order invariant");
  check(config.init_ctr==1&&config.ppu_id==0x01000011&&config.queue_id==0x8d000011,
        "capture does not modify native configuration or consume links");
  config.init_ctr=0;
  check(capture(out)&&out!=empty&&value(out,"ppu_id")==0x01000011&&
        value(out,"queue_id")==0x8d000011,"inactive retained native IDs are not erased");
  config.init_ctr=1;out=baseline;
  auto rejected=[&](bool ok,const char* why) {check(!ok&&!error.empty()&&out==baseline,why);};
  config.ppu_id=0x0100ffff;
  rejected(capture(out),"unknown PPU ID fails atomically");config.ppu_id=0x01000011;
  config.queue_id=0x8d00ffff;
  rejected(capture(out),"unknown queue ID fails atomically");config.queue_id=0x8d000011;
  rejected(l::capture(&config,{},queues,boundary,out,error),"missing native PPU inventory");
  rejected(l::capture(&config,ppus,{},boundary,out,error),"missing native queue inventory");
  config.init_ctr=0;
  rejected(l::capture(&config,{},queues,boundary,out,error),"retained stopped PPU ID must still resolve");
  rejected(l::capture(&config,ppus,{},boundary,out,error),"retained stopped queue ID must still resolve");
  config.init_ctr=1;config.ppu_id=0;
  rejected(capture(out),"active configuration missing PPU link");config.ppu_id=0x01000011;
  config.queue_id=0;
  rejected(capture(out),"active configuration missing queue link");config.queue_id=0x8d000011;
  ppus.push_back(ppus.front());
  rejected(capture(out),"duplicate PPU ID/address rejected");ppus.pop_back();
  ppus.push_back({ppus.front().object,0x0100ffff});
  rejected(capture(out),"aliased PPU address rejected");ppus.pop_back();
  ppus.push_back({ppu1.get(),ppus.front().guest_id});
  rejected(capture(out),"duplicate guest PPU ID rejected");ppus.pop_back();
  ppus.push_back({nullptr,0x0100ffff});
  rejected(capture(out),"null PPU reference rejected");ppus.pop_back();
  ppus.push_back({ppu1.get(),0});
  rejected(capture(out),"zero guest PPU ID rejected");ppus.pop_back();
  queues.push_back(queues.front());
  rejected(capture(out),"duplicate queue reference rejected");queues.pop_back();
  queues.push_back({queues.front().object,0x8d00ffff});
  rejected(capture(out),"aliased native queue address rejected");queues.pop_back();
  queues.push_back({&queue1,queues.front().guest_id});
  rejected(capture(out),"duplicate guest queue ID rejected");queues.pop_back();
  queues.push_back({nullptr,0x8d00ffff});
  rejected(capture(out),"null queue reference rejected");queues.pop_back();
  queues.push_back({&queue1,0});
  rejected(capture(out),"zero guest queue ID rejected");queues.pop_back();
  const auto saved=queues.front();queues.front().guest_id=0x8d00ffff;
  rejected(capture(out),"typed native queue ID mismatch rejected");queues.front()=saved;

  check(config.mtx.try_lock(),"hold actual native configuration writer lock");
  rejected(capture(out),"native try-read-lock failure preserves output");config.mtx.unlock();
  check(capture(out)&&out==baseline,"native lock released after failed capture");
  check(config.mtx.try_lock_shared(),"hold existing native reader");
  check(capture(out)&&out==baseline,"capture uses a genuine shared read lock");config.mtx.unlock_shared();
  check(config.mtx.try_lock(),"capture releases its native read lock");config.mtx.unlock();
  auto invalid=boundary;invalid.all_writers_excluded=false;
  rejected(l::capture(&config,ppus,queues,invalid,out,error),"full writer exclusion required");
  invalid=boundary;invalid.idm_read_locked=false;
  rejected(l::capture(&config,ppus,queues,invalid,out,error),"existing IDM read lease required");
  invalid=boundary;invalid.fxo_cpu_lifetimes_pinned=false;
  rejected(l::capture(&config,ppus,queues,invalid,out,error),"FXO/PPU/queue lifetimes required");
  invalid=boundary;invalid.generation=0;
  rejected(l::capture(&config,ppus,queues,invalid,out,error),"zero generation rejected");
  invalid=boundary;++invalid.generation;
  rejected(l::capture(&config,ppus,queues,invalid,out,error),"invented actual generation rejected");
  coordinator=nullptr;rejected(capture(out),"missing coordinator rejected");coordinator=&pause;
  check(pause.resume(generation),"resume real generation");
  rejected(capture(out),"resumed generation rejected");
  {
    emucap_rpcs3::PauseCoordinator::Actor actor(pause);
    boundary.generation=pause.request_pause();
    rejected(capture(out),"running real actor prevents snapshot");
    check(actor.begin_safe_wait(),"real actor enters safe wait");
    check(capture(out)&&out==baseline,"quiescent real actor permits scalar snapshot");
    check(pause.resume(boundary.generation)&&actor.end_safe_wait(),"real actor resumes");
  }
  boundary.generation=pause.request_pause();
  resume_generation=boundary.generation;resume_after_queries=4;
  rejected(capture(out),"generation invalidated before publication fails atomically");
  check(resume_after_queries==0&&!pause.is_quiescent(resume_generation),"actual coordinator was resumed during capture");
  check(config.mtx.try_lock(),"generation failure releases native lock");config.mtx.unlock();
  boundary.generation=pause.request_pause();
  check(capture(out)&&out==baseline,"fresh valid generation is not part of semantic state");
  pause.cancel();rejected(capture(out),"cancelled generation rejected");
  std::cout<<"rpcs3_libio_state: "<<checks<<" checks PASS\n";
}
