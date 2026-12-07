// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_runtime.h"
#include "native_profile.h"
#include "emucap_rpcs3_observation_guard.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/IdManager.h"
#include "Emu/Cell/PPUInterpreter.h"
#include "Emu/Cell/SPUInterpreter.h"
#include "emucap_rpcs3_ppu_interpreter_state.h"
#include "emucap_rpcs3_spu_interpreter_state.h"
#include "emucap_rpcs3_spu_compiler_idle.h"
#include "emucap_rpcs3_debug_workers_idle.h"
#include "emucap_rpcs3_jit_idle.h"
#include "emucap_rpcs3_cpu_limits.h"
namespace emucap_rpcs3::native_runtime {
bool capture(const std::function<bool()>& frozen,uint64_t generation,Words& output,std::string& error) {
  native_profile::Receipt birth;
  native_profile::Resolved selected;
  observation_guard::Guard<&::rsx::get_current_renderer> guard(generation,frozen);
  if(!guard.check(error)||!native_profile::read_resolved(selected,birth,error)||!guard.actual(error))return false;
  const auto retained=[&](uint64_t requested){
    native_profile::Receipt current;
    if(requested!=generation){error="native runtime callback requested a different generation";return false;}
    if(!guard.check(error)||!native_profile::read(current,error))return false;
    if(current!=birth){error="native runtime birth receipt changed";return false;}
    return guard.actual(error);
  };
  Words words;
  auto append=[&](const char* prefix,const auto& state){
    words.emplace_back(std::string(prefix)+"words_count",state.words.size());
    for(const auto& word:state.words)words.emplace_back(std::string(prefix)+word.first,word.second);
  };
  ppu_interpreter_state::Profile ppu_profile;
  ppu_interpreter_state::State ppu;
  if(!ppu_interpreter_state::observe_profile_outside_capture(ppu_profile,error)||
     !ppu_interpreter_state::capture(g_fxo->try_get<ppu_interpreter_rt>(),ppu_profile,{generation,true},ppu,error))return false;
  append("ppu_rt.",ppu);
  spu_interpreter_state::State spu;
  spu_interpreter_state::FrozenBoundary spu_boundary{generation,true,true,true,true,retained};
  const auto spu_profile=spu_interpreter_state::NativeAccess::observe_profile();
  if(!spu_interpreter_state::capture(g_fxo->try_get<spu_interpreter_rt>(),spu_profile,spu_boundary,spu,error))return false;
  append("spu_rt.",spu);
  spu_compiler_idle::State compiler;
  if(!spu_compiler_idle::capture({generation,true,true,true},compiler,error))return false;
  append("spu_compiler_idle.",compiler);
  debug_workers_idle::Words debug;
  if(!debug_workers_idle::capture(retained,generation,debug,error))return false;
  words.emplace_back("debug_workers.words_count",debug.size());
  for(const auto& word:debug)words.emplace_back("debug_workers."+word.first,word.second);
  jit_idle::State jit;
  // Both loader/code lifetime and static-from-birth proof are real retained
  // launch/controller leases, plus the native constructor/consumer registry.
  // This subset does not certify unrelated FXO/task/GUI producer families.
  if(!jit_idle::capture({generation,true,true,true},jit,error))return false;
  append("jit_idle.",jit);
  cpu_limits::State limits;
  if(!cpu_limits::capture({generation,true,true},limits,error))return false;
  append("cpu_limits.",limits);
  if(!retained(generation)){if(error.empty())error="native runtime lease/profile revoked";return false;}
  words.emplace_back("profile.schema",selected.spu_vertical_policy?3:2);words.emplace_back("profile.semantic_id",birth.semantic_profile_id);
  words.emplace_back("profile.ppu_decoder",birth.ppu_decoder);words.emplace_back("profile.spu_decoder",birth.spu_decoder);
  words.emplace_back("profile.llvm_precompilation",birth.llvm_precompilation);
  words.emplace_back("profile.spu_cache",selected.spu_cache);
  words.emplace_back("profile.mfc_transfers_shuffling",selected.mfc_transfers_shuffling);
  if(selected.spu_vertical_policy)words.emplace_back("profile.spu_vertical_policy",selected.spu_vertical_policy);
  if(!guard.actual(error))return false;
  output=std::move(words);error.clear();return true;
}
}
