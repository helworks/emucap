// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/Cell/PPUModule.h"
#include "Emu/Cell/Modules/cellPad.h"
#include "Input/pad_thread.h"
#include "emucap_rpcs3_pad_info.h"
#include "emucap_rpcs3.h"
#include "util/sysinfo.hpp"
#include <unistd.h>
#include <cstdlib>
#include <iostream>
namespace p=emucap_rpcs3::pad_info_state;
namespace {emucap_rpcs3::PauseCoordinator* coordinator=nullptr;unsigned checks=0;
void check(bool ok,const char* reason){++checks;if(!ok){std::cerr<<reason<<'\n';std::abort();}}}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
namespace pad {shared_mutex g_pad_mutex;}
namespace logs {registerer::registerer(channel&) {}}
namespace utils {u64 _get_main_tid(){return static_cast<u64>(getpid());}}
namespace fmt {[[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}}
void atomic_wait_engine::notify_one(const void*){check(false,"unexpected native mutex notification");}
int main(){
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;const auto gen=pause.request_pause();
  check(pause.wait_until_quiescent(gen),"actual freeze");
  const p::FrozenBoundary boundary{gen,true,true};unsigned proofs=0;
  p::VerifyDependencies verify=[&](std::uint64_t g,std::string&){++proofs;return g==gen&&pause.is_quiescent(g);};
  pad_info native;p::State absent,baseline,out;std::string error;
  check(p::capture(nullptr,boundary,verify,absent,error)&&proofs==1,"actual typed absence needs input/sys_config dependencies");
  check(p::capture(&native,boundary,verify,baseline,error)&&baseline!=absent,"actual native present all seven ports");
  check(baseline.words.size()==60,"presence raw max count and all 56 port fields");
  native.max_connect=UINT32_MAX;check(p::capture(&native,boundary,verify,out,error)&&out!=baseline&&native.max_connect.load()==UINT32_MAX,"full native max_connect not clamped by getter");native.max_connect=0;
  for(std::size_t i=0;i<native.port_setting.size();++i){
    native.port_setting[i]=0x80000000u+static_cast<u32>(i);check(p::capture(&native,boundary,verify,out,error)&&out!=baseline,"all port_setting high bits retained");native.port_setting[i]=0;
    auto& r=native.reported_info[i];
    auto mutate=[&](auto& field){field=0x8001;check(p::capture(&native,boundary,verify,out,error)&&out!=baseline,"every reported field on every port affects canonical state");field=0;};
    mutate(r.vendor_id);mutate(r.product_id);mutate(r.port_status);mutate(r.device_capability);mutate(r.device_type);mutate(r.pclass_type);mutate(r.pclass_profile);
  }
  check(p::capture(&native,boundary,verify,out,error)&&out==baseline,"all actual native fields restored without observation mutation");
  auto reject=[&](const p::FrozenBoundary& b,const p::VerifyDependencies& v,const char* why){out=baseline;error.clear();check(!p::capture(&native,b,v,out,error)&&out==baseline&&!error.empty(),why);};
  check(pad::g_pad_mutex.try_lock(),"hold actual native global pad writer");reject(boundary,verify,"native pad mutex busy fails immediately and atomically");pad::g_pad_mutex.unlock();
  check(pad::g_pad_mutex.try_lock_shared(),"hold genuine native pad reader");check(p::capture(&native,boundary,verify,out,error)&&out==baseline,"compatible real shared lock accepted");pad::g_pad_mutex.unlock_shared();
  reject(boundary,{},"unknown full pad/sys_config/input graph cannot be replaced by pad_info fields");
  p::VerifyDependencies unknown=[](std::uint64_t,std::string&){return false;};reject(boundary,unknown,"unverified input worker rejects");
  auto invalid=boundary;invalid.all_writers_excluded=false;reject(invalid,verify,"writer exclusion required");
  invalid=boundary;invalid.fxo_pad_input_lifetimes_pinned=false;reject(invalid,verify,"pad input lifetime required");
  invalid=boundary;invalid.generation=gen+1;reject(invalid,verify,"wrong generation rejected");
  invalid=boundary;invalid.generation=0;reject(invalid,verify,"zero generation rejected");
  coordinator=nullptr;reject(boundary,verify,"no native coordinator rejected");coordinator=&pause;
  p::VerifyDependencies revoke=[&](std::uint64_t g,std::string&){pause.resume(g);return true;};reject(boundary,revoke,"dependency cannot revoke actual generation then publish");
  std::cout<<"rpcs3_pad_info: "<<checks<<" actual native checks PASS\n";
}
