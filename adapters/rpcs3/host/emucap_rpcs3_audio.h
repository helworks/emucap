// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>
struct audio_port;
class cell_audio_thread;
struct audio_out_configuration;
namespace audio { struct audio_fxo; }
namespace emucap_rpcs3::audio_device {
using Words=std::vector<std::pair<std::string,std::uint64_t>>;
struct State {Words words;};
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool all_writers_excluded=false;
  bool audio_locks_held=false;
};
// Only the private development-static-ppu profile denies cellAudioInit. The
// ordinary/default adapter and unmanaged emulator keep their native behavior.
bool no_audio_profile();
// Called as the FIRST operation on the actual native audio worker, outside
// creator/IDM/audio locks. Registers/checkpoints its own actor, then terminates
// without starting a mixer/backend or reading a host audio timestamp.
bool run_no_audio_worker();
bool worker_observed();
void wait_until_worker_observed();
struct IdleView {
  std::span<const audio_port> ports;
  std::uint32_t initialized=0,shared_area=0,shared_address=0,shared_refs=0;
  bool shared_memory=false,port_memory=false,ringbuffer=false,backend=false;
  std::uint32_t update_configuration=0,free_port_count=0,key_count=0,event_period=0;
  std::span<const std::uint32_t> free_ports,free_indices;
  std::span<const std::uint64_t> event_sources,event_data3;
  std::size_t keys=0;
  std::uint64_t counter=0,start_time=0,last_period_end=0,dynamic_period=0;
  std::uint32_t average_playtime_bits=0;
  bool backend_failed=false,restart=false;
};
// Pin all typed objects and hold the actual audio/config locks with the same
// CPU/RSX/guest-memory frozen generation. No native service, mapping, clock,
// buffer getter, save, mixer update or callback is invoked here.
bool project_idle(const IdleView&,const FrozenBoundary&,State&,std::string&);
bool capture(const cell_audio_thread&,const FrozenBoundary&,State&,std::string&);
bool capture_mute(const audio::audio_fxo&,const FrozenBoundary&,State&,std::string&);
bool capture_output(const audio_out_configuration&,const FrozenBoundary&,State&,std::string&);
}
