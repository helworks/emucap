// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/Cell/lv2/sys_rsxaudio.h"
#include "emucap_rpcs3_rsxaudio.h"
#include <bit>
#include "emucap_rpcs3.h"
#include "emucap_rpcs3_audio.h"
#ifndef EMUCAP_RSXAUDIO_COMPONENT_TEST
#include "Emu/IdManager.h"
#endif
namespace emucap_rpcs3::rsxaudio {
namespace {
bool fail(std::string& error,const char* why){error=why;return false;}
}
Hardware observe_hardware(const ::rsxaudio_hw_param_t& h) {
    Hardware out;
    auto w=[&](auto value){out.words.push_back(static_cast<std::uint32_t>(value));};
    w(h.serial_freq_base);w(h.spdif_freq_base);w(h.avmulti_av_muted);
    w(h.serial.dma_en);w(h.serial.buf_empty_en);w(h.serial.muted);w(h.serial.en);
    w(h.serial.freq_div);w(h.serial.depth);
    out.active=h.serial.dma_en || h.serial.en;
    for(const auto& p:h.spdif){
        w(p.dma_en);w(p.buf_empty_en);w(p.muted);w(p.en);w(p.use_serial_buf);
        w(p.freq_div);w(p.depth);for(auto x:p.cs_data)w(x);
        out.active=out.active || p.dma_en || p.en;
    }
    for(const auto& p:h.hdmi){
        w(p.init);for(auto x:p.ch_cfg.map)w(x);w(p.ch_cfg.total_ch_cnt);
        for(auto x:p.info_frame)w(x);for(auto x:p.chstat)w(x);
        w(p.muted);w(p.force_mute);w(p.use_spdif_1);
    }
    for(auto x:h.avport_src)w(x);
    return out;
}
bool project(const DataView& d,const BackendView& a,const FrozenBoundary& b,State& output,std::string& error) {
    if(!b.generation || !b.all_writers_excluded || !b.workers_acknowledged || !b.no_audio_policy)
        return fail(error,"RSX audio: same-generation writer exclusion, actual worker acknowledgements and private NoAudio policy required");
    if(!d.initialized || !a.initialized || !d.worker_finished || !a.worker_finished)
        return fail(error,"RSX audio: actual initialized workers must finish their audited NoAudio entries");
    if(d.context_allocated || d.object_present || d.hardware.active || d.zero_period || d.in_wait)
        return fail(error,"RSX audio: live context, hardware, pending timer or native wait unsupported");
    for(bool active:d.timers_active)if(active)return fail(error,"RSX audio: active host-timed virtual timer unsupported");
    if(d.hardware.words.size()!=86 || d.output_bits.size()!=3072)
        return fail(error,"RSX audio: complete typed hardware and all output samples required");
    if(a.rsxaudio_provider || a.provider==2 || a.backend_present || a.use_aux || a.callback[8] || a.callback[11] ||
       a.ring_capacity || a.ring_used || a.aux_capacity || a.aux_used || a.thread_tmp_size || a.callback_tmp_size ||
       a.backend_error || a.device_changed)
        return fail(error,"RSX audio: backend, callback, private buffers or recovery work unsupported");
    State state;auto& words=state.words;
    auto w=[&](auto value){words.push_back(static_cast<std::uint32_t>(value));};
    w(0x52534155);w(1);w(1); // schema, version, enforced private NoAudio policy
    w(0x48575041);w(d.hardware.words.size());
    words.insert(words.end(),d.hardware.words.begin(),d.hardware.words.end());
    w(0x50434d42);w(d.output_bits.size());
    words.insert(words.end(),d.output_bits.begin(),d.output_bits.end());
    w(0x4241434b);for(auto x:a.callback)w(x);
    for(const auto& p:a.ports){w(p.frequency);w(p.channels);}
    w(a.current.frequency);w(a.current.channels);w(a.current_avport);
    w(a.emu_cfg_changed);w(a.ra_state_changed);w(a.provider);w(a.renderer);
    w(a.channels);w(a.layout);w(a.avport);
    output=std::move(state);error.clear();return true;
}
bool run_no_audio_worker() {
    if(!audio_device::no_audio_profile())return false;
    // No native audio/IO lock has been acquired at these FIRST entry hooks.
    // This is an actual actor checkpoint, never a native-wait acknowledgement.
    if(auto* pause=emucap_rpcs3_pause_coordinator()){
        ThreadActor actor(pause,true);
        if(actor)(void)ThreadActor::checkpoint();
    }
    return true;
}
#ifndef EMUCAP_RSXAUDIO_COMPONENT_TEST
bool no_audio_workers_finished() {
    if(!audio_device::no_audio_profile())return false;
    if(!g_fxo->is_init<rsx_audio_data>() || !g_fxo->is_init<rsx_audio_backend>())return false;
    const auto& data=g_fxo->get<rsx_audio_data>();
    const auto& backend=g_fxo->get<rsx_audio_backend>();
    return static_cast<thread_state>(data)==thread_state::finished &&
           static_cast<thread_state>(backend)==thread_state::finished;
}
bool capture(const ::named_thread<::rsxaudio_data_thread>& data,
             const ::named_thread<::rsxaudio_backend_thread>& backend,
             const FrozenBoundary& boundary,State& output,std::string& error) {
    const auto* pause=emucap_rpcs3_pause_coordinator();
    if(!audio_device::no_audio_profile() || !pause || !pause->is_quiescent(boundary.generation) ||
       !boundary.no_audio_policy || !boundary.generation ||
       !boundary.all_writers_excluded || !boundary.workers_acknowledged)
        return fail(error,"RSX audio: actual private NoAudio/frozen writer lease required before native reads");
    if(static_cast<thread_state>(data)!=thread_state::finished || static_cast<thread_state>(backend)!=thread_state::finished)
        return fail(error,"RSX audio: actual named workers have not completed their NoAudio checkpoints");
    DataView d;BackendView a;
    if(!data.emucap_capture_rsxaudio_data(d,error) || !backend.emucap_capture_rsxaudio_backend(a,error))return false;
    d.worker_finished=true;a.worker_finished=true;
    return project(d,a,boundary,output,error);
}
#endif
}
#ifndef EMUCAP_RSXAUDIO_COMPONENT_TEST
void rsxaudio_periodic_tmr::emucap_capture_rsxaudio_timer(emucap_rpcs3::rsxaudio::DataView& out) const {
    for(std::size_t i=0;i<vtmr_pool.size();++i)out.timers_active[i]=vtmr_pool[i].active;
    out.zero_period=zero_period;out.in_wait=in_wait;
    // Inactive blk_cnt/blk_time are host epochs, not guest state. NoAudio
    // prevents activation; enable_vtimer otherwise overwrites inactive epochs.
}
bool rsxaudio_data_thread::emucap_capture_rsxaudio_data(emucap_rpcs3::rsxaudio::DataView& output,std::string& error) const {
    namespace r=emucap_rpcs3::rsxaudio;
    r::DataView out;out.initialized=true;
    out.context_allocated=rsxaudio_ctx_allocated.load();out.object_present=!!rsxaudio_obj_ptr;
    if(out.context_allocated || out.object_present){error="RSX audio: active guest context unsupported";return false;}
    timer.emucap_capture_rsxaudio_timer(out);
    const auto hw=hw_param_ts.emucap_rsxaudio_current();
    if(!hw){error="RSX audio: native hardware transaction has no current typed value";return false;}
    out.hardware=r::observe_hardware(*hw);
    auto channel=[&](const auto& samples){for(float x:samples)out.output_bits.push_back(std::bit_cast<std::uint32_t>(x));};
    for(const auto& samples:output_buf.serial)channel(samples);
    for(const auto& port:output_buf.spdif)for(const auto& samples:port)channel(samples);
    output=std::move(out);error.clear();return true;
}
bool rsxaudio_backend_thread::emucap_capture_rsxaudio_backend(emucap_rpcs3::rsxaudio::BackendView& output,std::string& error) const {
    emucap_rpcs3::rsxaudio::BackendView out;out.initialized=true;
    const auto c=callback_cfg.load();
    out.callback={c.freq,c.target_volume,c.initial_volume,c.current_volume,
        static_cast<u32>(c.avport_idx),c.mute_state,c.input_ch_cnt,c.output_channel_layout,
        c.ready,c.convert_to_s16,c.cfg_changed,c.callback_active};
    out.provider=static_cast<u32>(new_emu_cfg.provider);
    out.rsxaudio_provider=new_emu_cfg.provider==audio_provider::rsxaudio;
    out.backend_present=!!backend;out.use_aux=use_aux_ringbuf;
    out.emu_cfg_changed=emu_cfg_changed;out.ra_state_changed=ra_state_changed;
    out.backend_error=backend_error_occured;out.device_changed=backend_device_changed;
    for(std::size_t i=0;i<out.ports.size();++i)
        out.ports[i]={static_cast<u32>(new_ra_state.port[i].freq),static_cast<u32>(new_ra_state.port[i].ch_cnt)};
    out.current={static_cast<u32>(backend_current_cfg.cfg.freq),static_cast<u32>(backend_current_cfg.cfg.ch_cnt)};
    out.current_avport=static_cast<u32>(backend_current_cfg.avport);
    out.renderer=static_cast<u32>(new_emu_cfg.renderer);out.channels=static_cast<u32>(new_emu_cfg.channels);
    out.layout=static_cast<u32>(new_emu_cfg.channel_layout);out.avport=static_cast<u32>(new_emu_cfg.avport);
    out.ring_capacity=ringbuf.get_total_size();out.ring_used=ringbuf.get_used_size();
    out.aux_capacity=aux_ringbuf.get_total_size();out.aux_used=aux_ringbuf.get_used_size();
    out.thread_tmp_size=thread_tmp_buf.size();out.callback_tmp_size=callback_tmp_buf.size();
    // Finished NoAudio workers never service these clocks or the resampler,
    // dumper, host device selector and OS backend. Any real backend/buffer rejects.
    output=std::move(out);error.clear();return true;
}
#endif
