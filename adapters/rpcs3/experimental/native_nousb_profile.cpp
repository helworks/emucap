// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_nousb_profile.h"
#include "native_input_profile.h"
#include "native_profile.h"
#include "Emu/System.h"
#include "Emu/system_config.h"
#include "Emu/IdManager.h"
#include "Input/pad_thread.h"
#include "Utilities/Thread.h"
#include <cstdio>
#include <cstdlib>
namespace emucap_rpcs3::private_nousb {
namespace {thread_local bool constructing=false;}
namespace detail {
BirthStateV1& birth_state_v1(){static auto* state=new BirthStateV1;return *state;}
[[noreturn]]void reject_v1(const char* locus) {
  birth_state_v1().revoke();
  std::fprintf(stderr,"[emucap-private-nousb] unsupported before effect: %s\n",locus);
  std::abort();
}
bool current_binding_v1(BindingV1& output,std::string& error) {
  native_profile::Receipt profile;
  if(!guest_unavailable_v1()||Emu.DeserialManager()||Emu.HasGui()||
     !native_input_profile::verify_current_v1(error)||!native_profile::read(profile,error)) {
    if(error.empty())error="NoUSB requires actual sealed private input/NoRestore";
    return false;
  }
  const char* generation=std::getenv("EMUCAP_GENERATION_HOME");
  if(!generation||!*generation){error="NoUSB generation missing";return false;}
  BindingV1 result;result.fxo=::g_fxo;result.epoch=profile.epoch;result.generation=generation;
  // Full current values. This is validation metadata, not a Guest witness.
  result.configuration=g_cfg.to_string()+"\n"+g_cfg_input.to_string();
  output=std::move(result);error.clear();return true;
}
}
void before_fxo_v1(const void* restore) {
  if(!guest_unavailable_v1())return;
  BindingV1 binding;std::string error;
  if(restore||!thread_ctrl::is_main()||+stx::g_launch_retainer||constructing||
     !detail::current_binding_v1(binding,error)||!detail::birth_state_v1().seal(binding,error))
    detail::reject_v1(error.empty()?"NoUSB requires unique pre-FXO main-thread birth":error.c_str());
  // No profile/USB mutex or Native reader lock is held across creation/join.
  constructing=true;
  detail::construct_and_join_v1(binding);
  constructing=false;
}
bool constructor_v1(void* object) {
  if(!guest_unavailable_v1())return false;
  BindingV1 binding;std::string error;
  if(!constructing||!thread_ctrl::is_main()||+stx::g_launch_retainer||
     !detail::current_binding_v1(binding,error)||!detail::birth_state_v1().construct(binding,object,error))
    detail::reject_v1(error.empty()?"NoUSB constructor outside unique pre-FXO creator":error.c_str());
  return true;
}
bool worker_v1(void* object) {
  if(!guest_unavailable_v1())return false;
  std::string error;WordsV1 words;
  // Actual constructor identity is checked BEFORE touching the supplied object.
  if(thread_ctrl::is_main()||!thread_ctrl::get_current()||
     !detail::birth_state_v1().worker_returning(object,error)||!detail::pristine_v1(object,words,error))
    detail::reject_v1(error.empty()?"NoUSB foreign worker entry":error.c_str());
  return true; // real named_thread entry publishes finished after this return
}
bool destructor_v1(void* object) {
  if(!guest_unavailable_v1())return false;
  std::string error;
  // Identity-only retirement; Native config statics may already be destroyed.
  if(!detail::birth_state_v1().retire(object,error))detail::reject_v1(error.c_str());
  WordsV1 words;
  if(!detail::pristine_v1(object,words,error))detail::reject_v1(error.c_str());
  return true;
}
void reject_external_v1(const char* locus){if(guest_unavailable_v1())detail::reject_v1(locus);}
extern "C" [[gnu::used,gnu::retain]]const char* emucap_private_nousb_abi_v1(){return runtime_abi_v1;}
}
