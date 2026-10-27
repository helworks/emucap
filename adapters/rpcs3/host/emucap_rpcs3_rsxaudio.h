// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>
template<class Context> class named_thread;
class rsxaudio_data_thread;
class rsxaudio_backend_thread;
struct rsxaudio_hw_param_t;
namespace emucap_rpcs3::rsxaudio {
struct FrozenBoundary {
    std::uint64_t generation=0;
    bool all_writers_excluded=false, workers_acknowledged=false, no_audio_policy=false;
};
struct Hardware {std::vector<std::uint32_t> words;bool active=false;};
struct DataView {
    bool initialized=false, worker_finished=false, context_allocated=false, object_present=false;
    bool zero_period=false, in_wait=false;
    std::array<bool,4> timers_active{};
    Hardware hardware;
    std::vector<std::uint32_t> output_bits;
};
struct Port {std::uint32_t frequency=48000,channels=2;};
struct BackendView {
    bool initialized=false,worker_finished=false,rsxaudio_provider=false,backend_present=false;
    bool use_aux=false,emu_cfg_changed=true,ra_state_changed=true;
    bool backend_error=false,device_changed=false;
    std::array<std::uint32_t,12> callback{};
    std::array<Port,5> ports{};
    Port current;
    std::uint32_t current_avport=0,provider=0,renderer=0,channels=2,layout=0,avport=0;
    std::uint64_t ring_capacity=0,ring_used=0,aux_capacity=0,aux_used=0;
    std::uint64_t thread_tmp_size=0,callback_tmp_size=0;
};
struct State {std::vector<std::uint32_t> words;bool operator==(const State&) const=default;};
Hardware observe_hardware(const ::rsxaudio_hw_param_t&);
// Private NoAudio only: active or incompletely represented work rejects without
// changing output. No host clocks, pointers, fd values, padding or native waits.
bool project(const DataView&,const BackendView&,const FrozenBoundary&,State&,std::string&);
bool capture(const ::named_thread<::rsxaudio_data_thread>&,
             const ::named_thread<::rsxaudio_backend_thread>&,
             const FrozenBoundary&,State&,std::string&);
// FIRST operation in each actual worker, outside creator/IDM/audio/IO locks.
// False preserves upstream behavior. True checkpoints its own actor then exits.
bool run_no_audio_worker();
// Lifecycle predicate only: does not join, wait, construct or acknowledge.
// Integration waits for it before requesting the first pause, cancellation-aware.
bool no_audio_workers_finished();
}
