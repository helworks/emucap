// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/Cell/Modules/cellAudio.h"
#include "Emu/Audio/audio_utils.h"
#include "emucap_rpcs3.h"
#include "emucap_rpcs3_audio.h"
#include <array>
#include <cstdlib>
#include <iostream>
#include <thread>
namespace a=emucap_rpcs3::audio_device;
namespace {
bool enabled=false;
emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
std::atomic<unsigned> checks{0};
void check(bool v,const char* why){++checks;if(!v){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}
}
namespace emucap_rpcs3::native_scheduler { bool enabled(){return ::enabled;} }
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
namespace logs { registerer::registerer(channel&){} }
int main(){
  check(!a::run_no_audio_worker(),"legacy worker falls through untouched");
  enabled=true;
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;
  std::thread worker([]{check(a::run_no_audio_worker(),"managed worker takes explicit no-audio branch");});
  a::wait_until_worker_observed();
  worker.join();
  const auto generation=pause.request_pause();
  check(pause.wait_until_quiescent(generation),"terminated no-audio worker cannot write during capture");
  std::array<audio_port,AUDIO_PORT_COUNT> ports{};
  std::array<std::uint32_t,AUDIO_PORT_COUNT> free_ports{},indices{};
  std::array<std::uint64_t,MAX_AUDIO_EVENT_QUEUES> sources{},data3{};
  a::IdleView view;view.ports=ports;view.free_ports=free_ports;view.free_indices=indices;
  view.event_sources=sources;view.event_data3=data3;
  a::FrozenBoundary boundary{generation,true,true};
  a::State state,repeat;std::string error;
  check(a::project_idle(view,boundary,state,error)&&error.empty(),"actual native closed ports project");
  check(a::project_idle(view,boundary,repeat,error)&&state.words==repeat.words,"idle projection repeat stable");
  ports[7].level=std::bit_cast<float>(0x80000000u);
  check(a::project_idle(view,boundary,repeat,error)&&state.words!=repeat.words,"raw negative zero port level retained");
  ports[7].level=0;repeat=state;
  view.initialized=1;
  check(!a::project_idle(view,boundary,repeat,error)&&repeat.words==state.words,"active audio unsupported atomically");
  view.initialized=0;ports[0].state=audio_port_state::opened;
  check(!a::project_idle(view,boundary,repeat,error),"open port rejected");
  ports[0].state=audio_port_state::closed;view.ringbuffer=true;
  check(!a::project_idle(view,boundary,repeat,error),"unprojected mixer buffer rejected");
  view.ringbuffer=false;view.start_time=1;
  check(!a::project_idle(view,boundary,repeat,error),"host mixer history cannot be omitted");
  view.start_time=0;view.keys=1;
  check(!a::project_idle(view,boundary,repeat,error),"queued guest notification rejected");
  view.keys=0;view.shared_memory=true;
  check(!a::project_idle(view,boundary,repeat,error),"native shared backing rejected in no-audio state");
  view.shared_memory=false;
  audio::audio_fxo mute;
  check(a::capture_mute(mute,boundary,state,error),"actual native mute captured");
  mute.audio_muted=true;
  check(a::capture_mute(mute,boundary,repeat,error)&&state.words!=repeat.words,"mute change detected");
  check(!a::project_idle(view,{generation,false,true},repeat,error),"writer exclusion required");
  check(!a::project_idle(view,{generation,true,false},repeat,error),"audio/config locks required");
  check(pause.resume(generation),"release frozen generation");
  check(a::worker_observed(),"terminated no-audio worker remains known");
  std::cout<<"rpcs3_audio_idle: "<<checks.load()<<" checks PASS\n";
}
