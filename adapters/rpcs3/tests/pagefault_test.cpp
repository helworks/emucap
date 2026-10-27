// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/Cell/lv2/sys_mmapper.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "emucap_rpcs3_pagefault.h"
#include "emucap_rpcs3.h"
#include "util/sysinfo.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <unistd.h>

namespace p=emucap_rpcs3::pagefault;
namespace {
unsigned checks=0;
emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why) {
  ++checks;
  if(!ok) { std::cerr<<"FAIL "<<why<<'\n';std::exit(1); }
}
std::uint64_t value(const p::State& state,const char* key) {
  const auto it=std::find_if(state.words.begin(),state.words.end(),
      [key](const auto& word){return word.first==key;});
  check(it!=state.words.end(),key);
  return it->second;
}
// The resolver accepts opaque pointer identities, never dereferences them.
// These tokens exercise that boundary without constructing/running native CPUs.
struct CpuToken { alignas(std::max_align_t) std::byte storage[16]{};
  const cpu_thread* get() const { return reinterpret_cast<const cpu_thread*>(storage); }
  cpu_thread* key() { return reinterpret_cast<cpu_thread*>(storage); }
};
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
namespace logs {registerer::registerer(channel&) {}}
// Standalone link boundaries: diagnostic/OS wait paths must never run in
// these try-lock tests. Keep the actual native mutex implementation intact.
namespace fmt {
[[noreturn]] void raw_range_error(std::source_location,usz,usz) { std::abort(); }
[[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz) { std::abort(); }
}
namespace utils { u64 _get_main_tid() { return static_cast<u64>(getpid()); } }
void atomic_wait_engine::notify_one(const void*) { check(false,"unexpected native OS notification"); }

int main() {
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;
  const auto generation=pause.request_pause();
  check(pause.wait_until_quiescent(generation),"real frozen generation");
  p::FrozenBoundary boundary{generation,true,true,true};
  page_fault_notification_entries notifications;
  page_fault_event_entries events;
  id_manager::g_id=0x8d000011;
  lv2_event_queue queue1(SYS_SYNC_FIFO,SYS_PPU_QUEUE,8,0,0);
  id_manager::g_id=0x8d000012;
  lv2_event_queue queue2(SYS_SYNC_FIFO,SYS_PPU_QUEUE,8,0,0);
  lv2_event_port port1(SYS_EVENT_PORT_LOCAL,0),port2(SYS_EVENT_PORT_LOCAL,0);
  std::vector<p::QueueRef> queues{{&queue1,0x8d000011},{&queue2,0x8d000012}};
  std::vector<p::PortRef> ports{{&port1,0x0e000001},{&port2,0x0e000002}};
  CpuToken cpu1,cpu2,relocated1,relocated2,unknown;
  p::ResolveCpu resolve=[&](const cpu_thread* cpu)->std::optional<std::uint32_t> {
    if(cpu==cpu1.get()||cpu==relocated1.get()) return 0x01000011;
    if(cpu==cpu2.get()||cpu==relocated2.get()) return 0x01000022;
    return std::nullopt;
  };
  p::State empty,baseline,out;
  std::string error="stale error";
  auto capture=[&](p::State& state) {
    return p::capture(&notifications,&events,queues,ports,boundary,resolve,state,error);
  };
  check(capture(empty)&&error.empty(),"actual native empty aggregates");
  check(value(empty,"notifications.present")==1&&value(empty,"notifications.count")==0&&
        value(empty,"events.present")==1&&value(empty,"events.count")==0,"present-empty counts");
  check(p::capture(nullptr,nullptr,queues,ports,boundary,resolve,out,error)&&out!=empty,
        "absent FXOs distinct from initialized empty");
  check(value(out,"notifications.present")==0&&value(out,"events.present")==0,"explicit absent flags");
  check(p::capture(&notifications,nullptr,queues,ports,boundary,resolve,out,error)&&out!=empty,
        "event FXO absence independent");
  check(p::capture(nullptr,&events,queues,ports,boundary,resolve,out,error)&&out!=empty,
        "notification FXO absence independent");

  notifications.entries={{0x20000000,0x8d000011,0x0e000001},
                         {0xffffffff,0x8d000012,0x0e000002}};
  events.events.emplace(cpu2.key(),0xfffffffe);
  events.events.emplace(cpu1.key(),0x12345678);
  check(capture(baseline),"complete native notification vector and event map");
  check(baseline.words.size()==16,"every native field emitted exactly once");
  check(value(baseline,"notifications.count")==2&&value(baseline,"events.count")==2,
        "all native entries counted");
  check(value(baseline,"notification.0.start_addr")==0x20000000&&
        value(baseline,"notification.0.event_queue_id")==0x8d000011&&
        value(baseline,"notification.0.port_id")==0x0e000001,"first notification full fields");
  check(value(baseline,"notification.1.start_addr")==0xffffffff&&
        value(baseline,"notification.1.event_queue_id")==0x8d000012&&
        value(baseline,"notification.1.port_id")==0x0e000002,"last notification full fields");
  check(value(baseline,"event.0.cpu_id")==0x01000011&&
        value(baseline,"event.0.addr")==0x12345678&&
        value(baseline,"event.1.cpu_id")==0x01000022&&
        value(baseline,"event.1.addr")==0xfffffffe,"stable guest CPU order and full addresses");
  check(capture(out)&&out==baseline,"repeated capture stable");
  const auto original=notifications.entries;
  notifications.entries.back().start_addr^=0x80000000;
  check(capture(out)&&out!=baseline,"last notification high address bits retained");
  notifications.entries=original;notifications.entries.back().event_queue_id=0x8d000011;
  check(capture(out)&&out!=baseline,"last notification queue ID retained");
  notifications.entries=original;notifications.entries.back().port_id=0x0e000001;
  check(capture(out)&&out!=baseline,"last notification port ID retained");
  notifications.entries=original;std::reverse(notifications.entries.begin(),notifications.entries.end());
  check(capture(out)&&out!=baseline,"notification order preserved");
  notifications.entries=original;
  events.events[cpu2.key()]^=0x80000000;
  check(capture(out)&&out!=baseline,"last canonical CPU fault address retained");
  events.events.clear();events.events.reserve(100);
  events.events.emplace(relocated1.key(),0x12345678);
  events.events.emplace(relocated2.key(),0xfffffffe);
  std::reverse(queues.begin(),queues.end());std::reverse(ports.begin(),ports.end());
  check(capture(out)&&out==baseline,"CPU relocation, bucket and reference order invariant");
  check(events.events.size()==2&&events.events.at(relocated2.key())==0xfffffffe&&
        notifications.entries.back().start_addr==0xffffffff,"native capture is non-consuming");
  events.events.erase(relocated2.key());
  check(capture(out)&&out!=baseline,"event cardinality retained");
  events.events.emplace(relocated2.key(),0xfffffffe);
  notifications.entries.pop_back();
  check(capture(out)&&out!=baseline,"notification cardinality retained");
  notifications.entries=original;out=baseline;

  auto rejected=[&](bool ok,const char* why) {
    check(!ok&&!error.empty()&&out==baseline,why);
  };
  notifications.entries.back().event_queue_id=0x8d00ffff;
  rejected(capture(out),"unknown queue reference fails atomically");
  notifications.entries=original;notifications.entries.back().port_id=0x0e00ffff;
  rejected(capture(out),"unknown port reference fails atomically");
  notifications.entries=original;
  rejected(p::capture(&notifications,&events,{},ports,boundary,resolve,out,error),"missing queue inventory");
  rejected(p::capture(&notifications,&events,queues,{},boundary,resolve,out,error),"missing port inventory");
  queues.push_back(queues.front());
  rejected(capture(out),"duplicate queue reference rejected");queues.pop_back();
  queues.push_back({queues.front().object,0x8d00ffff});
  rejected(capture(out),"aliased queue address rejected");queues.pop_back();
  auto saved=queues.front();queues.front().guest_id=0x8d00ffff;
  rejected(capture(out),"native queue ID mismatch rejected");queues.front()=saved;
  queues.push_back({nullptr,0x8d00ffff});
  rejected(capture(out),"null queue reference rejected");queues.pop_back();
  ports.push_back({ports.front().object,0x0e00ffff});
  rejected(capture(out),"aliased port address rejected");ports.pop_back();
  ports.push_back({&port1,ports.front().guest_id});
  rejected(capture(out),"duplicate port ID rejected");ports.pop_back();
  ports.push_back({nullptr,0x0e00ffff});
  rejected(capture(out),"null port reference rejected");ports.pop_back();
  ports.push_back({&port1,0});
  rejected(capture(out),"zero port ID rejected");ports.pop_back();
  events.events.emplace(unknown.key(),1);
  rejected(capture(out),"unknown CPU reference rejected");events.events.erase(unknown.key());
  events.events.emplace(nullptr,1);
  rejected(capture(out),"null CPU reference rejected");events.events.erase(nullptr);
  events.events.emplace(cpu1.key(),1);
  rejected(capture(out),"two CPU addresses with same guest ID rejected");events.events.erase(cpu1.key());
  rejected(p::capture(&notifications,&events,queues,ports,boundary,{},out,error),"missing CPU resolver");
  rejected(p::capture(&notifications,&events,queues,ports,boundary,
      [](const cpu_thread*){return std::optional<std::uint32_t>{0};},out,error),"zero resolved CPU ID");

  check(events.pf_mutex.try_lock(),"hold genuine native event writer lock");
  rejected(capture(out),"native event try-read-lock failure is atomic");events.pf_mutex.unlock();
  check(notifications.mutex.try_lock(),"hold genuine native notification writer lock");
  rejected(capture(out),"native notification try-read-lock failure is atomic");
  check(events.pf_mutex.try_lock(),"partial acquisition releases event read lock");
  events.pf_mutex.unlock();notifications.mutex.unlock();
  check(capture(out)&&out==baseline,"locks released after failures");
  check(events.pf_mutex.try_lock()&&notifications.mutex.try_lock(),"successful capture releases native locks");
  notifications.mutex.unlock();events.pf_mutex.unlock();
  auto invalid=boundary;invalid.all_writers_excluded=false;
  rejected(p::capture(&notifications,&events,queues,ports,invalid,resolve,out,error),"writer exclusion required");
  invalid=boundary;invalid.idm_read_locked=false;
  rejected(p::capture(&notifications,&events,queues,ports,invalid,resolve,out,error),"existing IDM read lease required");
  invalid=boundary;invalid.fxo_cpu_lifetimes_pinned=false;
  rejected(p::capture(&notifications,&events,queues,ports,invalid,resolve,out,error),"FXO and CPU lifetimes required");
  invalid=boundary;invalid.generation=0;
  rejected(p::capture(&notifications,&events,queues,ports,invalid,resolve,out,error),"zero generation rejected");
  invalid=boundary;++invalid.generation;
  rejected(p::capture(&notifications,&events,queues,ports,invalid,resolve,out,error),"invented generation rejected");
  coordinator=nullptr;
  rejected(capture(out),"unmanaged coordinator rejected");coordinator=&pause;
  check(pause.resume(generation),"resume real pause");
  rejected(capture(out),"resumed boundary rejected");
  {
    emucap_rpcs3::PauseCoordinator::Actor active(pause);
    boundary.generation=pause.request_pause();
    rejected(capture(out),"real running actor prevents capture");
    check(active.begin_safe_wait(),"actor enters audited safe wait");
    check(capture(out)&&out==baseline,"real actor quiescence allows capture");
    check(pause.resume(boundary.generation)&&active.end_safe_wait(),"actor resumes after capture");
  }
  const auto next=pause.request_pause();check(next!=generation,"new real generation");
  boundary.generation=next;
  p::ResolveCpu resume_during_resolve=[&](const cpu_thread* cpu) {
    pause.resume(next);return resolve(cpu);
  };
  rejected(p::capture(&notifications,&events,queues,ports,boundary,resume_during_resolve,out,error),
           "generation invalidated during capture rejected atomically");
  boundary.generation=pause.request_pause();
  check(capture(out)&&out==baseline,"generation is checked, never hashed into semantic state");
  pause.cancel();rejected(capture(out),"cancelled generation rejected");
  std::cout<<"rpcs3_pagefault: "<<checks<<" checks PASS\n";
}
