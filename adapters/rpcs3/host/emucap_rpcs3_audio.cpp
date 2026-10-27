// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "emucap_rpcs3_audio.h"
#include "emucap_rpcs3.h"
#include "native_scheduler.h"
#include "Emu/Cell/Modules/cellAudio.h"
#include "Emu/Cell/Modules/cellAudioOut.h"
#include "Emu/Audio/audio_utils.h"
#include <algorithm>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <mutex>

namespace emucap_rpcs3::audio_device {
namespace {
std::atomic<bool> observed{false};
std::mutex observation_mutex;
std::condition_variable observation_cv;
bool fail(std::string& error,const char* text){error=text;return false;}
void word(State& out,std::string key,std::uint64_t value){out.words.emplace_back(std::move(key),value);}
bool boundary_valid(const FrozenBoundary& b,std::string& error){
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!no_audio_profile()||!worker_observed()||!b.generation||!b.all_writers_excluded||!b.audio_locks_held||
      !pause||!pause->is_quiescent(b.generation))
    return fail(error,"audio requires private NoAudio policy, observed worker and shared frozen audio/config locks");
  return true;
}
}
bool no_audio_profile(){return native_scheduler::enabled();}
bool worker_observed(){return observed.load(std::memory_order_acquire);}
void wait_until_worker_observed(){
  std::unique_lock<std::mutex> lock(observation_mutex);
  observation_cv.wait(lock,[]{return worker_observed();});
}
bool run_no_audio_worker(){
  if(!no_audio_profile())return false;
  ThreadActor actor(emucap_rpcs3_pause_coordinator(),true);
  {
    std::lock_guard<std::mutex> lock(observation_mutex);
    observed.store(true,std::memory_order_release);
  }
  observation_cv.notify_all();
  // This is the worker's own checkpoint. The published lifecycle marker is
  // NOT an acknowledgement; the coordinator waits for the actual actor.
  (void)ThreadActor::checkpoint();
  return true;
}
bool project_idle(const IdleView& view,const FrozenBoundary& boundary,State& output,std::string& error){
  if(!boundary_valid(boundary,error))return false;
  if(view.ports.size()!=AUDIO_PORT_COUNT||view.free_ports.size()!=AUDIO_PORT_COUNT||
      view.free_indices.size()!=AUDIO_PORT_COUNT||view.event_sources.size()!=MAX_AUDIO_EVENT_QUEUES||
      view.event_data3.size()!=MAX_AUDIO_EVENT_QUEUES)
    return fail(error,"audio inventory is incomplete");
  if(view.initialized||view.shared_memory||view.port_memory||view.ringbuffer||view.backend||
      view.shared_refs||view.shared_area||view.shared_address||view.keys||view.update_configuration)
    return fail(error,"active or pending cellAudio resources are outside private NoAudio profile");
  // The profile branches BEFORE reset_counters/backend construction. These
  // actual fields must remain pristine; never hide a host-timed mixer history.
  if(view.counter||view.start_time||view.last_period_end||view.dynamic_period||
      view.average_playtime_bits||view.backend_failed||view.restart||view.event_period)
    return fail(error,"cellAudio mixer already progressed outside private NoAudio policy");
  State state;word(state,"schema",0x415544494f000001ull);word(state,"policy.no_audio",1);
  word(state,"initialized",view.initialized);word(state,"free_port_count",view.free_port_count);
  word(state,"key_count",view.key_count);word(state,"event_period",view.event_period);
  for(std::size_t i=0;i<view.ports.size();++i){
    const auto& port=view.ports[i];const auto prefix="port."+std::to_string(i);
    const auto status=port.state.load();
    if(status!=audio_port_state::closed||port.mapped)
      return fail(error,"open/mapped cellAudio port is outside private NoAudio profile");
    word(state,prefix+".state",static_cast<std::uint32_t>(status));
    word(state,prefix+".number",port.number);word(state,prefix+".server_index",port.server_index);
    word(state,prefix+".addr",port.addr.addr());word(state,prefix+".index",port.index.addr());
    word(state,prefix+".channels",port.num_channels);word(state,prefix+".blocks",port.num_blocks);
    word(state,prefix+".attr",port.attr);word(state,prefix+".position",port.cur_pos);
    word(state,prefix+".global_counter",port.global_counter);word(state,prefix+".active_counter",port.active_counter);
    word(state,prefix+".size",port.size);word(state,prefix+".timestamp",port.timestamp);
    word(state,prefix+".level",std::bit_cast<std::uint32_t>(port.level));
    const auto level=port.level_set.load();
    word(state,prefix+".target_level",std::bit_cast<std::uint32_t>(level.value));
    word(state,prefix+".increment",std::bit_cast<std::uint32_t>(level.inc));
    word(state,prefix+".previous_tag",port.prev_touched_tag_nr);
    for(std::size_t j=0;j<PORT_BUFFER_TAG_COUNT;++j)
      word(state,prefix+".last_tag."+std::to_string(j),std::bit_cast<std::uint32_t>(port.last_tag_value[j]));
    word(state,"free.port."+std::to_string(i),view.free_ports[i]);
    word(state,"free.index."+std::to_string(i),view.free_indices[i]);
  }
  for(std::size_t i=0;i<view.event_sources.size();++i){
    word(state,"event.source."+std::to_string(i),view.event_sources[i]);
    word(state,"event.data3."+std::to_string(i),view.event_data3[i]);
  }
  output=std::move(state);error.clear();return true;
}
bool capture_mute(const audio::audio_fxo& source,const FrozenBoundary& b,State& output,std::string& error){
  if(!boundary_valid(b,error))return false;
  State state;word(state,"schema",0x4155444d55544501ull);word(state,"muted",source.audio_muted.load());
  output=std::move(state);error.clear();return true;
}
#ifndef EMUCAP_AUDIO_COMPONENT_TEST
bool capture_output(const audio_out_configuration& source,const FrozenBoundary& b,State& output,std::string& error){
  if(!boundary_valid(b,error))return false;
  State state;word(state,"schema",0x4155444f55540001ull);
  auto mode=[&](const std::string& prefix,const CellAudioOutSoundMode& value){
    word(state,prefix+".type",value.type);word(state,prefix+".channel",value.channel);
    word(state,prefix+".fs",value.fs);word(state,prefix+".reserved",value.reserved);
    word(state,prefix+".layout",static_cast<std::uint32_t>(value.layout));
  };
  for(std::size_t i=0;i<source.out.size();++i){
    const auto& out=source.out[i];const auto prefix="output."+std::to_string(i);
    if(out.sound_modes.size()>256)return fail(error,"audio output mode inventory exceeds bound");
    word(state,prefix+".state",out.state);word(state,prefix+".channels",out.channels);
    word(state,prefix+".encoder",out.encoder);word(state,prefix+".downmixer",out.downmixer);
    word(state,prefix+".copy_control",out.copy_control);mode(prefix+".current",out.sound_mode);
    word(state,prefix+".modes",out.sound_modes.size());
    for(std::size_t j=0;j<out.sound_modes.size();++j)mode(prefix+".mode."+std::to_string(j),out.sound_modes[j]);
  }
  output=std::move(state);error.clear();return true;
}
#endif
}
#ifndef EMUCAP_AUDIO_COMPONENT_TEST
bool cell_audio_thread::emucap_capture_idle(const emucap_rpcs3::audio_device::FrozenBoundary& boundary,
    emucap_rpcs3::audio_device::State& output,std::string& error)const{
  using namespace emucap_rpcs3::audio_device;
  IdleView view;view.ports=ports;view.initialized=init.load();
  view.shared_area=shared_area;view.shared_address=shared_address;view.shared_refs=shared_refs;
  view.shared_memory=!!shared_memory;
  view.port_memory=std::any_of(port_memories.begin(),port_memories.end(),[](const auto& memory){return !!memory;});
  view.ringbuffer=!!ringbuffer;view.backend=!!cfg.backend;
  view.update_configuration=static_cast<std::uint32_t>(m_update_configuration.load());
  view.free_port_count=free_port_count;view.key_count=key_count;view.event_period=event_period;
  view.free_ports=free_ports;view.free_indices=free_indices;view.event_sources=event_sources;view.event_data3=event_data3;
  view.keys=keys.size();view.counter=m_counter;view.start_time=m_start_time;
  view.last_period_end=m_last_period_end;view.dynamic_period=m_dynamic_period;
  view.average_playtime_bits=std::bit_cast<std::uint32_t>(m_average_playtime);
  view.backend_failed=m_backend_failed;view.restart=m_audio_should_restart;
  return project_idle(view,boundary,output,error);
}
namespace emucap_rpcs3::audio_device {
bool capture(const cell_audio_thread& source,const FrozenBoundary& b,State& output,std::string& error){
  return source.emucap_capture_idle(b,output,error);
}
}
#endif
