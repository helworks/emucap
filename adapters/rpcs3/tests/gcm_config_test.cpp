// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Utilities/mutex.h"
#include "Emu/Cell/Modules/cellGcmSys.h"
#include "emucap_rpcs3_gcm_config.h"
#include "emucap_rpcs3.h"
#include <cstdlib>
#include <iostream>
#include <unistd.h>
namespace c=emucap_rpcs3::gcm_config_state;
namespace {unsigned checks=0;emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
namespace logs {registerer::registerer(channel&) {}}
namespace fmt {
[[noreturn]]void raw_range_error(std::source_location,usz,usz){std::abort();}
[[noreturn]]void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}
}
namespace utils {u64 _get_main_tid(){return static_cast<u64>(getpid());}}
void atomic_wait_engine::notify_one(const void*){check(false,"unexpected native OS wait notification");}
int main(){
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;const auto gen=pause.request_pause();
  check(pause.wait_until_quiescent(gen),"actual frozen generation");
  c::FrozenBoundary b{gen,true,true};c::State baseline,out;std::string error;
  gcm_config cfg{};
  check(c::capture(&cfg,b,baseline,error),"actual value-initialized native GCM config");
  check(c::capture(&cfg,b,out,error)&&out==baseline,"repeat capture stable");
  auto changed=[&](const char* why,auto change,auto restore){change();check(c::capture(&cfg,b,out,error)&&out!=baseline,why);restore();};
  changed("last IO map entry retained",[&]{cfg.IoMapTable[0xbff]=0xffff;},[&]{cfg.IoMapTable[0xbff]=0;});
  changed("full system mode retained",[&]{cfg.system_mode=0x8000000000000000ull;},[&]{cfg.system_mode=0;});
  changed("guest context callback address retained",[&]{cfg.current_context.callback=vm::cast(0x12345678);},[&]{cfg.current_context.callback=vm::null;});
  changed("big endian GPU frequency retained",[&]{cfg.current_config.coreFrequency=123456;},[&]{cfg.current_config.coreFrequency=0;});
  changed("guest offset table pointer retained",[&]{cfg.offsetTable.eaAddress=vm::cast(0xdead0000);},[&]{cfg.offsetTable.eaAddress=vm::null;});
  changed("GCM command geometry retained",[&]{cfg.gcm_info.segment_size=0x200;},[&]{cfg.gcm_info.segment_size=0x100;});
  changed("reserved local memory size retained",[&]{cfg.reserved_size=0xfedcba98;},[&]{cfg.reserved_size=0;});
  check(c::capture(nullptr,b,out,error)&&out!=baseline,"absence distinct from empty config");
  out=baseline;check(cfg.gcmio_mutex.try_lock(),"native fixture acquires writer without waiting");
  check(!c::capture(&cfg,b,out,error)&&out==baseline,"actual native writer mutex contention fails atomically");
  cfg.gcmio_mutex.unlock();
  check(c::capture(&cfg,b,out,error)&&out==baseline,"failed lock left native object intact");
  check(!c::capture(&cfg,{gen,false,true},out,error),"all writers excluded");
  check(!c::capture(&cfg,{gen,true,false},out,error),"independent RSX acknowledgement required");
  check(!c::capture(&cfg,{gen+1,true,true},out,error),"actual generation required");
  check(pause.resume(gen),"resume");
  check(!c::capture(&cfg,b,out,error),"resumed capture rejected");
  std::cout<<"rpcs3_gcm_config: "<<checks<<" checks PASS\n";
}
