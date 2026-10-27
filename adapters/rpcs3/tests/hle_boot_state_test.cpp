// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_hle_boot_state.h"
#include "emucap_rpcs3.h"
#include <cstdlib>
#include <iostream>
#ifdef EMUCAP_HLE_BOOT_NATIVE_TEST
void native_hle_checks();
#endif
namespace h=emucap_rpcs3::hle_boot_state;
namespace {emucap_rpcs3::PauseCoordinator* active=nullptr;unsigned checks=0;
void check(bool ok,const char* reason){++checks;if(!ok){std::cerr<<reason<<'\n';std::abort();}}}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return active;}
int main(){
  emucap_rpcs3::PauseCoordinator pause;active=&pause;
  const auto gen=pause.request_pause();check(pause.wait_until_quiescent(gen),"freeze");
  const h::FrozenBoundary boundary{gen,true,true};
  unsigned calls=0;h::VerifyDependencies verify=[&](std::uint64_t g,std::string&){++calls;return g==gen&&pause.is_quiescent(g);};
  h::View view;h::State absent,baseline,out;std::string error;
  check(h::project(view,boundary,verify,absent,error)&&calls==1,"absence requires external dependencies");
  view.locks_present=view.variables_marker_present=true;
  check(h::project(view,boundary,verify,baseline,error)&&baseline!=absent,"native presence preserved");
  auto reject=[&](const h::View& v,const h::FrozenBoundary& b,const h::VerifyDependencies& p,const char* why){out=baseline;error.clear();check(!h::project(v,b,p,out,error)&&out==baseline&&!error.empty(),why);};
  for(const auto value:{std::int64_t{1},std::int64_t{2},std::int64_t{-1},std::int64_t{-2},INT64_MAX,INT64_MIN}){
    auto changed=view;changed.lock_value=value;reject(changed,boundary,verify,"active HLE/evaluating/finalized/unknown lock state rejects");
  }
  auto changed=view;changed.locks_present=false;changed.lock_value=1;reject(changed,boundary,verify,"absent object cannot retain lock state");
  reject(view,boundary,{},"fieldless marker cannot certify external variable bindings");
  h::VerifyDependencies unknown=[](std::uint64_t,std::string&){return false;};reject(view,boundary,unknown,"unknown variable/profile/producer dependencies reject");
  auto invalid=boundary;invalid.all_writers_excluded=false;reject(view,invalid,verify,"writer exclusion required");
  invalid=boundary;invalid.fxo_hle_loader_lifetimes_pinned=false;reject(view,invalid,verify,"actual HLE loader FXO lifetime required");
  invalid=boundary;invalid.generation=0;reject(view,invalid,verify,"zero generation rejected");
  invalid=boundary;invalid.generation=gen+1;reject(view,invalid,verify,"unknown generation rejected");
  active=nullptr;reject(view,boundary,verify,"no coordinator rejected");active=&pause;
#ifdef EMUCAP_HLE_BOOT_NATIVE_TEST
  native_hle_checks();
#endif
  h::VerifyDependencies revoke=[&](std::uint64_t g,std::string&){pause.resume(g);return true;};
  reject(view,boundary,revoke,"dependency callback cannot revoke generation and publish");
  std::cout<<"rpcs3_hle_boot_state: "<<checks<<" checks PASS\n";
}
