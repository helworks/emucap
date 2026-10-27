// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_cpu_limits.h"
#include "emucap_rpcs3.h"
#include <cstdlib>
#include <iostream>
namespace c=emucap_rpcs3::cpu_limits;
namespace {emucap_rpcs3::PauseCoordinator* coordinator=nullptr;unsigned checks=0;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<why<<'\n';std::abort();}}}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
#ifdef EMUCAP_CPU_LIMITS_NATIVE_TEST
void native_cpu_limits_checks(const c::FrozenBoundary&);
#endif
int main(){
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;const auto gen=pause.request_pause();check(pause.wait_until_quiescent(gen),"actual freeze");
  const c::FrozenBoundary boundary{gen,true,true};c::View view;c::State absent,baseline,out;std::string error;
  check(c::project(view,boundary,absent,error),"two actual absence fields");
  view.precomp_present=view.limits_present=true;view.max_spu=6;
  check(c::project(view,boundary,baseline,error)&&baseline!=absent,"present native defaults preserved");
  auto changed=view;changed.disable=true;check(c::project(changed,boundary,out,error)&&out!=baseline,"precomp flag affects state");
  changed=view;changed.max_raw=UINT32_MAX;check(c::project(changed,boundary,out,error)&&out!=baseline,"raw SPU bound full bits");
  changed=view;changed.max_spu=UINT32_MAX;check(c::project(changed,boundary,out,error)&&out!=baseline,"managed SPU bound full bits without clamp");
  auto reject=[&](const c::View& v,const c::FrozenBoundary& b,const char* why){out=baseline;error.clear();check(!c::project(v,b,out,error)&&out==baseline&&!error.empty(),why);};
  changed=view;changed.precomp_present=false;changed.disable=true;reject(changed,boundary,"absent precomp cannot retain state");
  changed=view;changed.limits_present=false;reject(changed,boundary,"absent limits cannot retain fields");
  auto invalid=boundary;invalid.all_writers_excluded=false;reject(view,invalid,"writer exclusion required");
  invalid=boundary;invalid.fxo_cpu_loader_lifetimes_pinned=false;reject(view,invalid,"native lifetime required");
  invalid=boundary;invalid.generation=gen+1;reject(view,invalid,"wrong generation rejected");
  invalid=boundary;invalid.generation=0;reject(view,invalid,"zero generation rejected");
  coordinator=nullptr;reject(view,boundary,"unknown coordinator rejected");coordinator=&pause;
#ifdef EMUCAP_CPU_LIMITS_NATIVE_TEST
  native_cpu_limits_checks(boundary);
#endif
  pause.resume(gen);reject(view,boundary,"resumed generation cannot publish");
  std::cout<<"rpcs3_cpu_limits: "<<checks<<" checks PASS\n";
}
