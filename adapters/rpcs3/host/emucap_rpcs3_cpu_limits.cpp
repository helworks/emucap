// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_cpu_limits.h"
#include "emucap_rpcs3.h"
namespace emucap_rpcs3::cpu_limits {
namespace {bool fail(std::string& error,const char* why){error=why;return false;}}
bool valid_boundary(const FrozenBoundary& b,std::string& error) {
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!b.fxo_cpu_loader_lifetimes_pinned||
      !pause||!pause->is_quiescent(b.generation))
    return fail(error,"CPU limits require actual same-generation quiescence and pinned FXO/CPU/loader lifetimes with every writer excluded");
  return true;
}
bool project(const View& view,const FrozenBoundary& b,State& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  if((!view.precomp_present&&view.disable)||(!view.limits_present&&(view.max_raw||view.max_spu)))
    return fail(error,"absent CPU limit family cannot retain native fields");
  State state;state.words={{"schema",0x4350554c494d0001ull},{"disable_precomp_t.present",view.precomp_present},{"spu_limits_t.present",view.limits_present}};
  if(view.precomp_present)state.words.emplace_back("disable_precomp_t.disable",view.disable);
  if(view.limits_present){state.words.emplace_back("spu_limits_t.max_raw",view.max_raw);state.words.emplace_back("spu_limits_t.max_spu",view.max_spu);}
  if(!valid_boundary(b,error))return false;
  output=std::move(state);error.clear();return true;
}
bool capture(const FrozenBoundary& b,State& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  View view;if(!observe_precomp(b,view,error)||!observe_spu(b,view,error))return false;
  return project(view,b,output,error);
}
}
