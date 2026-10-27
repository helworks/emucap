// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Utilities/mutex.h"
#include "Emu/Cell/Modules/cellGcmSys.h"
#include "emucap_rpcs3_gcm_config.h"
#include "emucap_rpcs3.h"
#include <shared_mutex>
namespace emucap_rpcs3::gcm_config_state {
namespace {
bool valid(const FrozenBoundary& b,std::string& error){
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!b.rsx_acknowledged||!pause||!pause->is_quiescent(b.generation)){
    error="GCM config requires actual same-generation FXO/CPU/RSX/auxiliary exclusion";return false;
  }
  return true;
}
void word(State& state,std::string key,std::uint64_t value){state.words.emplace_back(std::move(key),value);}
}
bool capture(::gcm_config* source,const FrozenBoundary& b,State& output,std::string& error){
  if(!valid(b,error))return false;
  std::shared_lock<::shared_mutex> lock;
  if(source){
    lock=std::shared_lock<::shared_mutex>(source->gcmio_mutex,std::try_to_lock);
    if(!lock.owns_lock()){error="GCM IO mapping mutex is held outside frozen lease";return false;}
  }
  State state;word(state,"schema",0x47434d4346470001ull);word(state,"present",source!=nullptr);
  if(source){
    const auto& cfg=*source;
    word(state,"zculls_addr",cfg.zculls_addr);word(state,"buffers_addr",cfg.gcm_buffers.addr());
    word(state,"tiles_addr",cfg.tiles_addr);word(state,"context_addr",cfg.ctxt_addr);
    word(state,"config.local_addr",cfg.current_config.localAddress);word(state,"config.io_addr",cfg.current_config.ioAddress);
    word(state,"config.local_size",cfg.current_config.localSize);word(state,"config.io_size",cfg.current_config.ioSize);
    word(state,"config.memory_frequency",cfg.current_config.memoryFrequency);word(state,"config.core_frequency",cfg.current_config.coreFrequency);
    word(state,"context.begin",cfg.current_context.begin.addr());word(state,"context.end",cfg.current_context.end.addr());
    word(state,"context.current",cfg.current_context.current.addr());word(state,"context.callback",cfg.current_context.callback.addr());
    word(state,"info.config_addr",cfg.gcm_info.config_addr);word(state,"info.context_addr",cfg.gcm_info.context_addr);
    word(state,"info.control_addr",cfg.gcm_info.control_addr);word(state,"info.command_size",cfg.gcm_info.command_size);
    word(state,"info.segment_size",cfg.gcm_info.segment_size);
    word(state,"offset.io_addr",cfg.offsetTable.ioAddress.addr());word(state,"offset.ea_addr",cfg.offsetTable.eaAddress.addr());
    word(state,"system_mode",cfg.system_mode);word(state,"local_size",cfg.local_size);word(state,"local_addr",cfg.local_addr);
    word(state,"reserved_size",cfg.reserved_size.load());
    static_assert(std::extent_v<decltype(cfg.IoMapTable)> == 0xc00);
    word(state,"io_map.count",std::size(cfg.IoMapTable));
    for(std::size_t i=0;i<std::size(cfg.IoMapTable);++i)word(state,"io_map."+std::to_string(i),cfg.IoMapTable[i]);
  }
  if(!valid(b,error))return false;
  output=std::move(state);error.clear();return true;
}
}
