// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_service_counters.h"
#include "emucap_rpcs3.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
namespace c=emucap_rpcs3::service_counters;
namespace {
unsigned checks=0,coordinator_calls=0,revoke_at=0,swap_at=0;
emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
emucap_rpcs3::PauseCoordinator* replacement=nullptr;
std::uint64_t frozen_generation=0;
bool fail_ppu=false,fail_config=false,revoke_in_config=false;
c::View native_view;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}
std::uint64_t value(const c::State& state,const std::string& key) {
  const auto it=std::find_if(state.words.begin(),state.words.end(),[&](const auto& w){return w.first==key;});
  check(it!=state.words.end(),"canonical field exists");return it->second;
}
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator() {
  ++coordinator_calls;
  if(revoke_at==coordinator_calls)coordinator->resume(frozen_generation);
  if(swap_at==coordinator_calls)coordinator=replacement;
  return coordinator;
}
// Isolated reader fixtures exercise orchestration/failure atomicity. Production
// readers are separately compiled in both complete defining native TUs.
namespace emucap_rpcs3::service_counters {
bool observe_ppu(const FrozenBoundary&,View& out,std::string& error) {
  if(fail_ppu){error="fixture PPU unavailable";return false;}
  out.thread_index_present=native_view.thread_index_present;out.thread_index=native_view.thread_index;return true;
}
bool observe_config(const FrozenBoundary&,View& out,std::string& error) {
  if(fail_config){error="fixture config unavailable";return false;}
  if(revoke_in_config)coordinator->resume(frozen_generation);
  out.service_event_id_present=native_view.service_event_id_present;
  out.next_service_event_id=native_view.next_service_event_id;return true;
}
}
#ifdef EMUCAP_SERVICE_COUNTERS_NATIVE_TEST
void native_counter_checks(const c::FrozenBoundary&);
#endif
int main() {
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;
  const auto gen=pause.request_pause();frozen_generation=gen;
  check(pause.wait_until_quiescent(gen),"real frozen generation");
  const c::FrozenBoundary boundary{gen,true,true};
  c::View view;c::State absent,baseline,out;std::string error="old";
  check(c::project(view,boundary,absent,error)&&error.empty(),"verified absence admits");
  check(value(absent,"thread_index_allocator.present")==0&&value(absent,"service_event_id.present")==0,"both exact presences retained");
  check(absent.words.size()==3,"absent fields carry no fabricated values");
  view.thread_index_present=view.service_event_id_present=true;
  check(c::project(view,boundary,baseline,error)&&baseline!=absent,"present zero counters differ from absence");
  check(value(baseline,"thread_index_allocator.index")==0&&value(baseline,"service_event_id.next_id")==0,"zero counter fields retained");
  auto ppu_absent=view;ppu_absent.thread_index_present=false;
  check(c::project(ppu_absent,boundary,out,error)&&out!=baseline&&out!=absent&&out.words.size()==4&&
        value(out,"thread_index_allocator.present")==0&&value(out,"service_event_id.present")==1,"independent PPU absence retained");
  auto event_absent=view;event_absent.service_event_id_present=false;
  check(c::project(event_absent,boundary,out,error)&&out!=baseline&&out!=absent&&out.words.size()==4&&
        value(out,"thread_index_allocator.present")==1&&value(out,"service_event_id.present")==0,"independent service absence retained");
  for(unsigned bit=0;bit<64;++bit) {
    auto changed=view;changed.thread_index=std::uint64_t{1}<<bit;
    check(c::project(changed,boundary,out,error)&&out!=baseline&&value(out,"thread_index_allocator.index")==changed.thread_index,"each u64 bit preserved");
  }
  for(unsigned bit=0;bit<32;++bit) {
    auto changed=view;changed.next_service_event_id=std::uint32_t{1}<<bit;
    check(c::project(changed,boundary,out,error)&&out!=baseline&&value(out,"service_event_id.next_id")==changed.next_service_event_id,"each u32 bit preserved");
  }
  view.thread_index=UINT64_MAX;view.next_service_event_id=UINT32_MAX;
  check(c::project(view,boundary,out,error)&&value(out,"thread_index_allocator.index")==UINT64_MAX&&value(out,"service_event_id.next_id")==UINT32_MAX,"all counter bits including wrap boundary retained");
  auto reject=[&](const c::View& candidate,const c::FrozenBoundary& b,const char* why) {
    out=baseline;error.clear();check(!c::project(candidate,b,out,error)&&out==baseline&&!error.empty(),why);
  };
  auto changed=view;changed.thread_index_present=false;reject(changed,boundary,"absent PPU cannot retain data");
  changed=view;changed.service_event_id_present=false;reject(changed,boundary,"absent service cannot retain data");
  auto invalid=boundary;invalid.all_writers_excluded=false;reject(view,invalid,"unknown writers reject");
  reject({},invalid,"unknown writers reject even absence");
  invalid=boundary;invalid.fxo_cpu_loader_service_lifetimes_pinned=false;reject(view,invalid,"unknown lifetimes reject");
  reject({},invalid,"unknown lifetimes reject even absence");
  invalid=boundary;invalid.generation=0;reject(view,invalid,"unknown generation rejects");
  invalid=boundary;invalid.generation=gen+1;reject(view,invalid,"stale generation rejects");
  reject({},invalid,"stale absence still rejects");
  coordinator=nullptr;reject(view,boundary,"unmanaged coordinator rejects");coordinator=&pause;
  native_view=view;
  check(c::capture(boundary,out,error)&&value(out,"thread_index_allocator.index")==UINT64_MAX&&value(out,"service_event_id.next_id")==UINT32_MAX,"capture composes both readers");
  fail_ppu=true;out=baseline;check(!c::capture(boundary,out,error)&&out==baseline,"first reader fails atomically");fail_ppu=false;
  fail_config=true;out=baseline;check(!c::capture(boundary,out,error)&&out==baseline,"second reader fails atomically");fail_config=false;
#ifdef EMUCAP_SERVICE_COUNTERS_NATIVE_TEST
  native_counter_checks(boundary);
#endif
  emucap_rpcs3::PauseCoordinator other;
  check(other.wait_until_quiescent(other.request_pause()),"second coordinator frozen at same numeric generation");
  replacement=&other;coordinator_calls=0;swap_at=3;out=baseline;
  check(!c::project(view,boundary,out,error)&&out==baseline,"coordinator identity replacement fails atomically");
  swap_at=0;coordinator=&pause;
  coordinator_calls=0;revoke_at=3;out=baseline;
  check(!c::project(view,boundary,out,error)&&out==baseline,"revoked during final check rejects atomically");revoke_at=0;
  auto newer=pause.request_pause();check(newer!=gen&&pause.wait_until_quiescent(newer),"new actual generation");
  reject(view,boundary,"old generation fails after new lease");frozen_generation=newer;
  c::FrozenBoundary fresh{newer,true,true};revoke_in_config=true;out=baseline;
  check(!c::capture(fresh,out,error)&&out==baseline,"reader revocation cannot publish partial output");revoke_in_config=false;
  out=baseline;check(!c::capture(fresh,out,error)&&out==baseline,"resumed boundary rejects capture");
  coordinator=&other;other.cancel();out=baseline;
  check(!c::project(view,{1,true,true},out,error)&&out==baseline,"cancelled coordinator rejects");
  std::cout<<"rpcs3_service_counters: "<<checks<<" checks PASS";
#ifdef EMUCAP_SERVICE_COUNTERS_NATIVE_TEST
  std::cout<<"; actual native local types + genuine atomic_t u64/u32";
#endif
  std::cout<<'\n';
}
