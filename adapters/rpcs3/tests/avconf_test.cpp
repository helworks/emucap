// SPDX-License-Identifier: GPL-2.0-or-later
// Included after the exact native hidden class and its EOF observer.
#include "emucap_rpcs3_avconf.h"
#include "emucap_rpcs3.h"
#include "util/sysinfo.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <unistd.h>

namespace a=emucap_rpcs3::avconf;
namespace {
unsigned checks=0,resume_after_queries=0;
std::uint64_t resume_generation=0;
emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why) {
  ++checks;
  if(!ok) { std::cerr<<"FAIL "<<why<<'\n';std::exit(1); }
}
std::uint64_t value(const a::State& state,const std::string& key) {
  const auto it=std::find_if(state.words.begin(),state.words.end(),
      [&](const auto& word){return word.first==key;});
  check(it!=state.words.end(),key.c_str());return it->second;
}
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator() {
  if(coordinator&&resume_after_queries&&--resume_after_queries==0)
    coordinator->resume(resume_generation);
  return coordinator;
}
// Test-only construction boundary: keep the exact native class and field
// lifetimes, with ordinary default member initialization. Do not run native
// construction, consult global host settings or initialize/poll mic devices.
avconf_manager::avconf_manager() = default;
// The actual native mutex is linked. Unexpected diagnostics/OS notifications
// trap rather than bringing native service infrastructure into this fixture.
namespace logs {registerer::registerer(channel&) {}}
namespace fmt {
[[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz) { std::abort(); }
}
namespace utils {u64 _get_main_tid() {return static_cast<u64>(getpid());}}
void atomic_wait_engine::notify_one(const void*) {check(false,"unexpected native OS notification");}

int main() {
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;
  const auto generation=pause.request_pause();
  check(pause.wait_until_quiescent(generation),"real frozen generation");
  a::FrozenBoundary boundary{generation,true,true};
  avconf_manager manager;
  a::State empty,baseline,out;
  std::string error="stale error";
  auto capture=[&](a::State& state){return a::capture(&manager,boundary,state,error);};
  check(capture(empty)&&error.empty(),"actual native initialized empty manager");
  check(value(empty,"present")==1&&value(empty,"devices.count")==0&&
        value(empty,"inDeviceMode")==0,"native empty presence and mode");
  check(a::capture(nullptr,boundary,out,error)&&out!=empty,"absent FXO differs from initialized empty");
  check(value(out,"present")==0&&value(out,"devices.count")==0,"explicit absent FXO state");
  manager.devices.resize(2);
  for(std::size_t i=0;i<manager.devices.size();++i) {
    auto& d=manager.devices[i];
    d.info.portType=3;d.info.availableModeCount=1;d.info.state=1;d.info.deviceNumber=static_cast<u8>(i);
    d.info.deviceId=0xfedcba9876543210ull+i;d.info.type=0x89abcdef01234567ull+i;
    for(std::size_t j=0;j<std::size(d.info.reserved);++j)d.info.reserved[j]=static_cast<u8>(0x80+j);
    for(std::size_t j=0;j<std::size(d.info.name);++j)d.info.name[j]=static_cast<char>('A'+j%26);
    d.info.name[63]=static_cast<char>(0xfe);
    for(std::size_t j=0;j<std::size(d.info.availableModes);++j) {
      auto& m=d.info.availableModes[j];m.type=static_cast<u8>(j);m.channel=2;m.fs=static_cast<u16>(0x8000+j);
      for(std::size_t k=0;k<std::size(m.reserved);++k)m.reserved[k]=static_cast<u8>(0xe0+k);
    }
    d.full_device_name=std::string(130,'x');
    d.full_device_name[65]='\0';d.full_device_name.back()=static_cast<char>(0x80+i);
  }
  manager.inDeviceMode=CELL_AUDIO_IN_MULTI_DEVICE_MODE_10;
  check(capture(baseline),"actual complete native vector of device records");
  check(value(baseline,"device.1.info.reserved.11")==0x8b,"last device guest-returned reserved tail");
  check(value(baseline,"device.1.info.deviceId")==0xfedcba9876543211ull&&
        value(baseline,"device.1.info.type")==0x89abcdef01234568ull,"complete native big-endian u64 values");
  check(value(baseline,"device.1.info.availableModeCount")==1&&
        value(baseline,"device.1.info.availableModes.count")==16&&
        value(baseline,"device.1.info.availableModes.15.type")==15&&
        value(baseline,"device.1.info.availableModes.15.fs")==0x800f&&
        value(baseline,"device.1.info.availableModes.15.reserved.3")==0xe3,"all physical modes beyond advertised count");
  check(value(baseline,"device.1.info.name.63")==0xfe,"nonterminated guest name retains unsigned tail byte");
  check(value(baseline,"device.1.full_device_name.length")==130&&
        value(baseline,"device.1.full_device_name.65")==0&&
        value(baseline,"device.1.full_device_name.129")==0x81,"full native string length, embedded NUL and suffix");
  check(baseline.words.size()==657,"every actual field and string byte represented once");
  check(capture(out)&&out==baseline,"repeated capture stable");

  // Each mutation independently proves that one actual field/byte participates.
  auto changed=[&](auto& field,const char* why) {
    const auto saved=field;field=+field^1u;
    check(capture(out)&&out!=baseline,why);field=saved;
  };
  for(auto& d:manager.devices) {
    changed(d.info.portType,"port type retained");
    changed(d.info.availableModeCount,"advertised mode count retained");
    changed(d.info.state,"device state retained");
    changed(d.info.deviceNumber,"device number retained");
    changed(d.info.deviceId,"device ID retained");changed(d.info.type,"device type retained");
    for(auto& byte:d.info.reserved)changed(byte,"every device reserved byte retained");
    for(auto& byte:d.info.name)changed(byte,"every fixed guest name byte retained");
    for(auto& mode:d.info.availableModes) {
      changed(mode.type,"every physical mode coding type retained");
      changed(mode.channel,"every physical mode channel retained");
      changed(mode.fs,"every physical mode sample frequency bits retained");
      for(auto& byte:mode.reserved)changed(byte,"every physical mode reserved byte retained");
    }
    for(auto& byte:d.full_device_name)changed(byte,"every full native string byte retained");
  }
  auto saved_mode=manager.inDeviceMode;
  for(auto mode:{CELL_AUDIO_IN_SINGLE_DEVICE_MODE,CELL_AUDIO_IN_MULTI_DEVICE_MODE,CELL_AUDIO_IN_MULTI_DEVICE_MODE_2}) {
    manager.inDeviceMode=mode;check(capture(out)&&out!=baseline,"native input mode retained");
  }
  manager.inDeviceMode=saved_mode;
  auto saved_name=manager.devices.back().full_device_name;
  manager.devices.back().full_device_name.push_back('\0');
  check(capture(out)&&out!=baseline&&value(out,"device.1.full_device_name.length")==131,
        "trailing NUL changes full string length");
  manager.devices.back().full_device_name=saved_name;
  std::reverse(manager.devices.begin(),manager.devices.end());
  check(capture(out)&&out!=baseline,"native vector order retained");
  std::reverse(manager.devices.begin(),manager.devices.end());
  const auto saved_tail=manager.devices.back();manager.devices.pop_back();
  check(capture(out)&&out!=baseline&&value(out,"devices.count")==1,"full vector cardinality retained");
  manager.devices.push_back(saved_tail);
  manager.devices.reserve(100);manager.devices[0].full_device_name.reserve(500);
  check(capture(out)&&out==baseline,"host allocation capacities and pointer relocation are excluded");
  avconf_manager relocated;relocated.devices=manager.devices;relocated.inDeviceMode=manager.inDeviceMode;
  check(a::capture(&relocated,boundary,out,error)&&out==baseline,"FXO relocation leaves identical logical state");
  check(manager.devices.size()==2&&manager.devices.back().full_device_name==saved_name&&
        manager.devices.back().info.availableModes[15].reserved[3]==0xe3,"capture does not consume native device state");
  const auto saved_devices=manager.devices;
  manager.devices.resize(17);
  manager.devices.back().info.reserved[11]=0x9f;
  check(capture(out)&&value(out,"devices.count")==17&&value(out,"device.16.info.reserved.11")==0x9f,
        "complete native vector is not capped at sixteen guest API results");
  manager.devices=saved_devices;
  manager.devices.assign(1,avconf_manager::device_info{});
  check(capture(out)&&value(out,"devices.count")==1&&value(out,"device.0.full_device_name.length")==0,
        "empty full device name still has explicit record and length");
  manager.devices=saved_devices;out=baseline;
  auto rejected=[&](bool ok,const char* why){check(!ok&&!error.empty()&&out==baseline,why);};
  const a::detail::DeviceRef unknown{nullptr,"unresolved"};
  rejected(a::detail::project(true,0,std::span(&unknown,1),boundary,&pause,out,error),"null native device reference rejected atomically");
  check(manager.mutex.try_lock(),"hold genuine native device writer lock");
  rejected(capture(out),"native try-read-lock failure preserves output");manager.mutex.unlock();
  check(manager.mutex.try_lock_shared(),"hold genuine native reader");
  check(capture(out)&&out==baseline,"capture uses a genuine shared reader lock");manager.mutex.unlock_shared();
  check(manager.mutex.try_lock(),"successful snapshot releases native mutex");manager.mutex.unlock();
  auto invalid=boundary;invalid.all_writers_excluded=false;
  rejected(a::capture(&manager,invalid,out,error),"all FXO/CPU/auxiliary writers must be excluded");
  invalid=boundary;invalid.fxo_cpu_aux_lifetimes_pinned=false;
  rejected(a::capture(&manager,invalid,out,error),"FXO/CPU/auxiliary lifetimes required");
  invalid=boundary;invalid.generation=0;
  rejected(a::capture(&manager,invalid,out,error),"zero generation rejected");
  invalid=boundary;++invalid.generation;
  rejected(a::capture(&manager,invalid,out,error),"invented generation rejected");
  coordinator=nullptr;rejected(capture(out),"unmanaged session rejected");coordinator=&pause;
  check(pause.resume(generation),"resume actual generation");
  rejected(capture(out),"resumed generation rejected");
  {
    emucap_rpcs3::PauseCoordinator::Actor actor(pause);
    boundary.generation=pause.request_pause();
    rejected(capture(out),"running real actor prevents snapshot");
    check(actor.begin_safe_wait(),"real actor enters safe wait");
    check(capture(out)&&out==baseline,"quiescent real actor permits snapshot");
    check(pause.resume(boundary.generation)&&actor.end_safe_wait(),"real actor resumes");
  }
  boundary.generation=pause.request_pause();resume_generation=boundary.generation;resume_after_queries=4;
  rejected(capture(out),"actual generation invalidated before publication preserves output");
  check(resume_after_queries==0&&!pause.is_quiescent(resume_generation),"actual coordinator resumed during capture");
  check(manager.mutex.try_lock(),"generation failure releases native lock");manager.mutex.unlock();
  boundary.generation=pause.request_pause();
  check(capture(out)&&out==baseline,"valid generation is checked, never hashed");
  pause.cancel();rejected(capture(out),"cancelled generation rejected");
  std::cout<<"rpcs3_avconf: "<<checks<<" checks PASS\n";
}
