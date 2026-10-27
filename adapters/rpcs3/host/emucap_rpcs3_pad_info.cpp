// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/Cell/PPUModule.h"
#include "Emu/Cell/Modules/cellPad.h"
#include "Input/pad_thread.h"
#include "emucap_rpcs3_pad_info.h"
#include "emucap_rpcs3.h"
#include <shared_mutex>
namespace emucap_rpcs3::pad_info_state {
namespace {
bool fail(std::string& error,const char* reason){error=reason;return false;}
bool valid(const FrozenBoundary& b,std::string& error) {
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!b.fxo_pad_input_lifetimes_pinned||
      !pause||!pause->is_quiescent(b.generation))
    return fail(error,"pad metadata requires actual same-generation quiescence and pinned FXO/pad/input lifetimes with all writers excluded");
  return true;
}
}
bool capture(const ::pad_info* source,const FrozenBoundary& b,const VerifyDependencies& verify,State& output,std::string& error) {
  if(!valid(b,error))return false;
  if(!verify)return fail(error,"actual pad/input/sys_config dependency verification is missing");
  if(!verify(b.generation,error)) {
    if(error.empty())error="actual pad/input/sys_config state is unknown or unsupported";
    return false;
  }
  if(!valid(b,error))return false;
  std::shared_lock lock(::pad::g_pad_mutex,std::try_to_lock);
  if(!lock.owns_lock())return fail(error,"native global pad mutex is busy");
  State state;state.words={{"schema",0x504144494e464f01ull},{"present",source!=nullptr}};
  if(source) {
    static_assert(CELL_PAD_MAX_PORT_NUM==7);
    static_assert(std::tuple_size_v<decltype(source->port_setting)> == 7);
    static_assert(std::tuple_size_v<decltype(source->reported_info)> == 7);
    state.words.emplace_back("max_connect",source->max_connect.load());
    state.words.emplace_back("ports.count",source->port_setting.size());
    for(std::size_t i=0;i<source->port_setting.size();++i) {
      const auto key="port."+std::to_string(i)+".";const auto& r=source->reported_info[i];
      auto word=[&](const char* name,std::uint64_t value){state.words.emplace_back(key+name,value);};
      word("setting",source->port_setting[i]);word("vendor_id",r.vendor_id);word("product_id",r.product_id);
      word("port_status",r.port_status);word("device_capability",r.device_capability);word("device_type",r.device_type);
      word("pclass_type",r.pclass_type);word("pclass_profile",r.pclass_profile);
    }
  }
  if(!valid(b,error))return false;
  output=std::move(state);error.clear();return true;
}
}
