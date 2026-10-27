// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/Cell/lv2/sys_rsxaudio.h"
#include "emucap_rpcs3_rsxaudio.h"
#include "emucap_rpcs3_audio.h"
#include "emucap_rpcs3.h"
#include <cstdlib>
#include <iostream>
#include <new>
#include <thread>
namespace {
bool private_no_audio=true;
emucap_rpcs3::PauseCoordinator* current_pause=nullptr;
unsigned admission_mutations=0;
}
namespace emucap_rpcs3::audio_device {bool no_audio_profile(){return private_no_audio;}}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return current_pause;}
namespace logs {registerer::registerer(channel&) {}}
namespace utils {u64 _get_main_tid(){return 1;}}
namespace fmt {
[[noreturn]]void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}
[[noreturn]]void raw_range_error(std::source_location,usz,usz){std::abort();}
}
namespace r=emucap_rpcs3::rsxaudio;
unsigned checks=0;
void check(bool ok,const char* what){++checks;if(!ok){std::cerr<<"FAIL: "<<what<<'\n';std::exit(1);}}
#include "rsxaudio-admission.inc"
int main(){
    rsxaudio_hw_param_t hardware;
    r::DataView data;data.initialized=true;data.worker_finished=true;
    data.hardware=r::observe_hardware(hardware);data.output_bits.resize(3072);
    r::BackendView backend;backend.initialized=true;backend.worker_finished=true;
    backend.callback={48000,10000,10000,10000,0,31,2,1,0,0,0,0};
    r::FrozenBoundary frozen{7,true,true,true};r::State baseline{{0x1234}},out;
    std::string error;
    check(data.hardware.words.size()==86,"all actual native hardware fields represented");
    check(r::project(data,backend,frozen,baseline,error),"actual typed idle state projects");
    check(r::project(data,backend,frozen,out,error)&&out==baseline,"stable repeated capture");
    auto changed=[&](const char* why,auto change,auto restore){
        change();check(r::project(data,backend,frozen,out,error)&&out!=baseline,why);
        restore();check(r::project(data,backend,frozen,out,error)&&out==baseline,"field restoration canonical");
    };
    changed("serial sample format retained",[&]{hardware.serial.depth=RsxaudioSampleSize::_32BIT;data.hardware=r::observe_hardware(hardware);},[&]{hardware.serial.depth=RsxaudioSampleSize::_16BIT;data.hardware=r::observe_hardware(hardware);});
    changed("SPDIF channel status retained",[&]{hardware.spdif[1].cs_data[5]^=1;data.hardware=r::observe_hardware(hardware);},[&]{hardware.spdif[1].cs_data[5]^=1;data.hardware=r::observe_hardware(hardware);});
    changed("HDMI channel map tail retained",[&]{hardware.hdmi[1].ch_cfg.map[7]=7;data.hardware=r::observe_hardware(hardware);},[&]{hardware.hdmi[1].ch_cfg.map[7]=0;data.hardware=r::observe_hardware(hardware);});
    changed("AV port source retained",[&]{hardware.avport_src[4]=RsxaudioPort::SPDIF_1;data.hardware=r::observe_hardware(hardware);},[&]{hardware.avport_src[4]=RsxaudioPort::INVALID;data.hardware=r::observe_hardware(hardware);});
    changed("last output sample raw NaN payload retained",[&]{data.output_bits.back()=0x7fa12345;},[&]{data.output_bits.back()=0;});
    changed("first output negative zero retained",[&]{data.output_bits.front()=0x80000000;},[&]{data.output_bits.front()=0;});
    changed("backend public sample rate retained",[&]{backend.callback[0]=44100;},[&]{backend.callback[0]=48000;});
    changed("backend public channel count retained",[&]{backend.callback[6]=8;},[&]{backend.callback[6]=2;});
    changed("last pending port parameters retained",[&]{backend.ports[4].frequency=96000;},[&]{backend.ports[4].frequency=48000;});
    changed("pending reconfiguration retained",[&]{backend.ra_state_changed=false;},[&]{backend.ra_state_changed=true;});
    auto rejects=[&](const char* why,auto change,auto restore){
        out=baseline;change();check(!r::project(data,backend,frozen,out,error)&&out==baseline&&!error.empty(),why);restore();
    };
    rejects("generation absent rejects",[&]{frozen.generation=0;},[&]{frozen.generation=7;});
    rejects("missing writer exclusion rejects",[&]{frozen.all_writers_excluded=false;},[&]{frozen.all_writers_excluded=true;});
    rejects("missing worker acknowledgement rejects",[&]{frozen.workers_acknowledged=false;},[&]{frozen.workers_acknowledged=true;});
    rejects("NoAudio admission proof required",[&]{frozen.no_audio_policy=false;},[&]{frozen.no_audio_policy=true;});
    rejects("allocated context unsupported",[&]{data.context_allocated=true;},[&]{data.context_allocated=false;});
    rejects("shared guest object unsupported",[&]{data.object_present=true;},[&]{data.object_present=false;});
    rejects("active timer unsupported",[&]{data.timers_active[3]=true;},[&]{data.timers_active[3]=false;});
    rejects("data worker not completed unsupported",[&]{data.worker_finished=false;},[&]{data.worker_finished=true;});
    rejects("timer native wait not safe checkpoint",[&]{data.in_wait=true;},[&]{data.in_wait=false;});
    rejects("active hardware unsupported",[&]{hardware.serial.en=true;data.hardware=r::observe_hardware(hardware);},[&]{hardware.serial.en=false;data.hardware=r::observe_hardware(hardware);});
    rejects("active provider unsupported",[&]{backend.rsxaudio_provider=true;},[&]{backend.rsxaudio_provider=false;});
    rejects("real backend unsupported",[&]{backend.backend_present=true;},[&]{backend.backend_present=false;});
    rejects("backend callback active unsupported",[&]{backend.callback[11]=1;},[&]{backend.callback[11]=0;});
    rejects("allocated audio ring unsupported even if empty",[&]{backend.ring_capacity=4096;},[&]{backend.ring_capacity=0;});
    rejects("private callback buffer unsupported",[&]{backend.callback_tmp_size=1;},[&]{backend.callback_tmp_size=0;});
    rejects("partial output buffer rejects",[&]{data.output_bits.pop_back();},[&]{data.output_bits.push_back(0);});
    alignas(rsxaudio_hw_param_t) std::array<unsigned char,sizeof(rsxaudio_hw_param_t)> a,b;
    a.fill(0xa5);b.fill(0x5a);
    auto* p=new(a.data())rsxaudio_hw_param_t;auto* q=new(b.data())rsxaudio_hw_param_t;
    check(r::observe_hardware(*p).words==r::observe_hardware(*q).words,"native padding and relocated object addresses excluded");
    p->~rsxaudio_hw_param_t();q->~rsxaudio_hw_param_t();
    frozen.generation=8;check(r::project(data,backend,frozen,out,error)&&out==baseline,"freeze generation is validation metadata");
    check_admission_guards();
    private_no_audio=false;check(!r::run_no_audio_worker(),"outside private NoAudio preserves native worker body");
    private_no_audio=true;
    emucap_rpcs3::PauseCoordinator pause;current_pause=&pause;
    auto generation=pause.request_pause();std::atomic<bool> returned=false,took_branch=false;
    std::thread worker([&]{took_branch=r::run_no_audio_worker();returned=true;});
    while(pause.actor_count()!=1)std::this_thread::yield();
    check(pause.wait_until_quiescent(generation),"actual ThreadActor registered and parked");
    check(!returned,"native worker cannot pass checkpoint while paused");
    check(pause.resume(generation),"matching logical generation resumes worker");
    worker.join();check(took_branch,"private native entry takes NoAudio branch");
    check(returned&&pause.actor_count()==0,"worker returns before native timer/backend and unregisters");
    current_pause=nullptr;
    std::cout<<"rpcs3_rsxaudio: "<<checks<<" checks PASS\n";
}
