// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_profile.h"
#include "emucap_rpcs3_spu_vertical_policy.h"
#include "native_scheduler.h"
#include "Emu/system_config.h"
#include "Emu/System.h"
#include <cstdlib>
#include <cstring>
#include <array>
#include "Utilities/Thread.h"

namespace emucap_rpcs3::native_profile {
namespace {
// Native FXO destructors can outlive unrelated translation-unit globals.
Seal& profile_seal(){static auto* value=new Seal;return *value;}
struct Workers {std::mutex mutex;std::array<WorkerStatus,3> status{};bool ambiguous=false;};
Workers& workers(){static auto* value=new Workers;return *value;}
Resolved observe() {
  static_assert(static_cast<uint32_t>(ppu_decoder_type::_static)==0);
  static_assert(static_cast<uint32_t>(spu_decoder_type::_static)==0);
  Resolved result;
  result.ppu_decoder=static_cast<uint32_t>(g_cfg.core.ppu_decoder.get());
  result.spu_decoder=static_cast<uint32_t>(g_cfg.core.spu_decoder.get());
  result.mfc_transfers_shuffling=static_cast<uint32_t>(g_cfg.core.mfc_transfers_shuffling.get());
#ifdef EMUCAP_RPCS3_NATIVE_SPU_VERTICAL_V1
  result.spu_vertical_policy=spu_vertical_policy::resolve(std::getenv("EMUCAP_RPCS3_NATIVE_SPU_VERTICAL"),true);
#else
  result.spu_vertical_policy=spu_vertical_policy::resolve(std::getenv("EMUCAP_RPCS3_NATIVE_SPU_VERTICAL"),false);
#endif
  result.llvm_precompilation=bool(g_cfg.core.llvm_precompilation);
  result.spu_cache=bool(g_cfg.core.spu_cache);
  result.ppu_prof=bool(g_cfg.core.ppu_prof);result.spu_prof=bool(g_cfg.core.spu_prof);
  result.spu_debug=bool(g_cfg.core.spu_debug);result.ppu_debug=bool(g_cfg.core.ppu_debug);
  result.ppu_history=bool(g_cfg.core.ppu_call_history);
  const auto watchdog=private_watchdog::require_policy_v1();
  result.watchdog_policy=watchdog.id;result.watchdog_bundle=watchdog.bundle;
  result.configuration=g_cfg.to_string();return result;
}
}
bool requested() {
  static const bool value=[] {
    const char* text=std::getenv("EMUCAP_RPCS3_NATIVE_PROFILE");
    return text&&std::strcmp(text,"static-ppu-spu-v2")==0;
  }();
  return value;
}
bool seal_resolved_before_fxo(std::string& error) {
  if(!requested()&&std::getenv("EMUCAP_RPCS3_NATIVE_SPU_VERTICAL")){error="SPU vertical mode requires actual Native static birth profile";return false;}
  if(!requested()){error.clear();return true;}
  if(!native_scheduler::enabled()){error="native birth profile requires the private scheduler";return false;}
  if(Emu.DeserialManager()){error="native birth profile forbids upstream deserialization";return false;}
  if(!profile_seal().establish(observe(),error))return false;
  spu_compiler_idle::register_profile_reader(&read);
  return true;
}
bool read(Receipt& output,std::string& error) {
  Resolved selected;return read_resolved(selected,output,error);
}
bool read_resolved(Resolved& selected,Receipt& output,std::string& error) {
  if(!requested()){error="native birth profile was not selected before process entry";return false;}
  const auto actual=observe();
  if(!profile_seal().read(actual,output,error))return false;
  selected=actual;return true;
}
void register_idle_worker(unsigned family,WorkerStatus status) {
  auto& state=workers();std::lock_guard lock(state.mutex);
  if(family>=state.status.size()||!status){state.ambiguous=true;return;}
  if(state.status[family]&&state.status[family]!=status){state.ambiguous=true;return;}
  state.status[family]=status;
}
bool wait_until_idle_workers(const std::function<bool()>& cancelled,std::string& error) {
  if(!requested()){error.clear();return true;}
  if(!cancelled){error="native idle-worker wait requires boot cancellation";return false;}
  std::array<WorkerStatus,3> status;
  {auto& state=workers();std::lock_guard lock(state.mutex);
   if(state.ambiguous){error="ambiguous native idle-worker readers";return false;}status=state.status;}
  for(const auto getter:status)if(!getter){error="missing native idle-worker reader";return false;}
  for(;;) {
    Receipt receipt;if(!read(receipt,error))return false;
    bool finished=true;for(const auto getter:status)finished&=getter();
    if(finished){error.clear();return true;}
    if(cancelled()){error="native idle-worker startup cancelled";return false;}
    // Only actual launched/finished Native state grants readiness. This host
    // poll never contributes a Guest tick/deadline or a quiescence ACK.
    thread_ctrl::wait_for(1000);
  }
}
}
