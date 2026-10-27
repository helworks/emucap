// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef EMUCAP_BOOT_TAGS_NATIVE_TEST
// System.cpp includes X11 before the late sidecar header. Preserve this macro.
#define Expose 12
#endif
#include "emucap_rpcs3_boot_tags.h"
#ifndef EMUCAP_BOOT_TAGS_NATIVE_TEST
static_assert(Expose==12);
#undef Expose
#endif
#include "emucap_rpcs3.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
namespace b=emucap_rpcs3::boot_tags;
namespace {
unsigned checks=0;
emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::abort();}}
std::uint64_t value(const b::State& state,const std::string& key) {
  const auto it=std::find_if(state.words.begin(),state.words.end(),[&](const auto& w){return w.first==key;});
  check(it!=state.words.end(),"canonical field exists");return it->second;
}
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
#ifdef EMUCAP_BOOT_TAGS_NATIVE_TEST
void native_boot_tags_checks(const b::FrozenBoundary&,const b::VerifyDependency&);
#endif
int main() {
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;
  const auto gen=pause.request_pause();check(pause.wait_until_quiescent(gen),"actual frozen generation");
  const b::FrozenBoundary boundary{gen,true,true};
  bool none_from_birth=true,postponed_idle=true,pause_ui_idle=true;
  unsigned verified=0;
  b::VerifyDependency verify=[&](b::Dependency dependency,std::uint64_t generation,std::string& error) {
    ++verified;
    if(generation!=gen||!pause.is_quiescent(gen)){error="fixture generation unavailable";return false;}
    switch(dependency) {
    case b::Dependency::none_from_birth:return none_from_birth;
    case b::Dependency::postponed_init_idle:return postponed_idle;
    case b::Dependency::upstream_pause_ui_idle:return pause_ui_idle;
    }
    return false;
  };
  b::View view;view.native_load=b::NativeLoad::no_deserializer;
  b::State absent,baseline,out;std::string error="stale";
  check(b::project(view,boundary,verify,absent,error)&&error.empty(),"three actual absence records require verified dependencies");
  check(verified==3,"every independent dependency checked even for absence");
  check(value(absent,"init_pushed.present")==0&&value(absent,"awake_pushed.present")==0&&value(absent,"thread_t.present")==0,"all three presences encoded");
  view.init_present=view.awake_present=view.pause_present=true;
  check(b::project(view,boundary,verify,baseline,error)&&baseline!=absent,"present pristine tags differ from absent");
  check(value(baseline,"init_pushed.pushed")==0&&value(baseline,"init_pushed.inited")==0&&
        value(baseline,"awake_pushed.pushed")==0&&value(baseline,"awake_pushed.count")==0&&
        value(baseline,"thread_t.nonnull")==0,"all pristine semantic fields retained");
  check(b::project(view,boundary,verify,out,error)&&out==baseline,"repeated projection stable");
  auto reject=[&](const b::View& candidate,const b::FrozenBoundary& frozen,const b::VerifyDependency& proof,const char* why) {
    out=baseline;error.clear();check(!b::project(candidate,frozen,proof,out,error)&&out==baseline&&!error.empty(),why);
  };
  auto changed=view;changed.init_pushed=true;reject(changed,boundary,verify,"pushed init continuation unsupported atomically");
  changed=view;changed.init_inited=0x80000000u;reject(changed,boundary,verify,"full high inited bits cannot be normalized to pristine");
  changed=view;changed.init_inited=1;reject(changed,boundary,verify,"completed restore is outside fresh-boot bound");
  changed=view;changed.awake_pushed=true;reject(changed,boundary,verify,"pushed postponed-init closure unsupported");
  changed=view;changed.awake_count=1;reject(changed,boundary,verify,"every retained PPU map reference unsupported");
  changed=view;changed.pause_thread_nonnull=true;reject(changed,boundary,verify,"nonnull pause worker unsupported even if reported finished elsewhere");
  changed=view;changed.native_load=b::NativeLoad::unknown;reject(changed,boundary,verify,"unknown native deserializer status unsupported");
  changed=view;changed.native_load=b::NativeLoad::deserializer_present;reject(changed,boundary,verify,"actual native restore path unsupported");
  reject(view,boundary,{},"default unknown dependency callback rejects pristine fields");
  none_from_birth=false;reject(view,boundary,verify,"current null deserializer cannot replace no-restore-from-birth proof");none_from_birth=true;
  postponed_idle=false;reject(view,boundary,verify,"detached or pending PostponeInit closure rejects empty visible tags");postponed_idle=true;
  pause_ui_idle=false;reject(view,boundary,verify,"queued or in-flight native pause UI work rejects null worker");pause_ui_idle=true;
  for(unsigned i=0;i<3;++i) {
    changed=view;
    if(i==0)changed.init_present=false;
    if(i==1)changed.awake_present=false;
    if(i==2)changed.pause_present=false;
    check(b::project(changed,boundary,verify,out,error)&&out!=baseline,"independent family presence retained");
  }
  auto invalid=boundary;invalid.all_writers_excluded=false;reject(view,invalid,verify,"all writer exclusion required");
  invalid=boundary;invalid.fxo_cpu_loader_ui_lifetimes_pinned=false;reject(view,invalid,verify,"actual FXO CPU loader UI lifetimes must be pinned");
  invalid=boundary;invalid.generation=gen+1;reject(view,invalid,verify,"stale actual generation rejected");
  invalid=boundary;invalid.generation=0;reject(view,invalid,verify,"zero generation rejected");
  coordinator=nullptr;reject(view,boundary,verify,"unmanaged session rejects");coordinator=&pause;
#ifdef EMUCAP_BOOT_TAGS_NATIVE_TEST
  native_boot_tags_checks(boundary,verify);
#endif
  unsigned callbacks=0;
  b::VerifyDependency revoke=[&](b::Dependency,std::uint64_t,std::string&){if(++callbacks==3)pause.resume(gen);return true;};
  reject(view,boundary,revoke,"callback cannot revoke actual frozen generation then publish output");
  check(callbacks==3,"generation revoked by final proof callback");
  const auto newer=pause.request_pause();check(newer!=gen&&pause.wait_until_quiescent(newer),"new freeze has a new actual generation");
  reject(view,boundary,verify,"older freeze cannot admit newer boundary");
  check(pause.resume(newer),"resume current generation");
  reject(view,{newer,true,true},verify,"resumed boundary fails atomically");
  std::cout<<"rpcs3_boot_tags: "<<checks<<" checks PASS";
#ifdef EMUCAP_BOOT_TAGS_NATIVE_TEST
  std::cout<<"; extracted native local types and genuine mutex";
#endif
  std::cout<<'\n';
}
