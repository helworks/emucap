// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/RSX/Utils/rsx_utils.h"
#include "Emu/Cell/Modules/cellResc.h"
#include "emucap_rpcs3_video_config.h"
#include <array>
#include <bit>
#include <mutex>

namespace emucap_rpcs3::video_config {
namespace {
struct Registry {std::mutex mutex;std::array<Reader,2> readers{};bool ambiguous=false;};
Registry& registry(){static Registry r;return r;}
bool fail(std::string& error,const char* why){error=why;return false;}
}
void register_reader(Family family,Reader reader){
    auto& r=registry();std::lock_guard lock(r.mutex);const auto i=static_cast<std::uint32_t>(family);
    if(i>=r.readers.size()||!reader){r.ambiguous=true;return;}
    if(r.readers[i]&&r.readers[i]!=reader){r.ambiguous=true;return;}
    r.readers[i]=reader;
}
bool project_avconf(bool initialized,const rsx::avconf* v,Words& output,std::string& error){
    if(!initialized&&v)return fail(error,"avconf object contradicts uninitialized FXO lifecycle");
    Words words={{"video.avconf.fxo_initialized",initialized},{"video.avconf.present",v!=nullptr}};
    if(v){
        words.emplace_back("video.avconf.stereo_enabled",v->stereo_enabled);
        words.emplace_back("video.avconf.format",v->format);
        words.emplace_back("video.avconf.aspect",v->aspect);
        words.emplace_back("video.avconf.resolution_id",v->resolution_id);
        words.emplace_back("video.avconf.scanline_pitch",v->scanline_pitch);
        words.emplace_back("video.avconf.gamma_bits",std::bit_cast<std::uint32_t>(v->gamma.load()));
        words.emplace_back("video.avconf.resolution_x",v->resolution_x);
        words.emplace_back("video.avconf.resolution_y",v->resolution_y);
        words.emplace_back("video.avconf.state",v->state.load());
        words.emplace_back("video.avconf.scan_mode",v->scan_mode);
    }
    output=std::move(words);error.clear();return true;
}
bool project_resc(bool initialized,const cell_resc_manager* v,Words& output,std::string& error){
    if(!initialized&&v)return fail(error,"RESC object contradicts uninitialized FXO lifecycle");
    Words words={{"video.resc.fxo_initialized",initialized},{"video.resc.present",v!=nullptr}};
    if(v){
        words.emplace_back("video.resc.is_initialized",v->is_initialized.load());
        words.emplace_back("video.resc.buffer_mode",v->buffer_mode);
        words.emplace_back("video.resc.config.size",v->config.size);
        words.emplace_back("video.resc.config.resource_policy",v->config.resource_policy);
        words.emplace_back("video.resc.config.support_modes",v->config.support_modes);
        words.emplace_back("video.resc.config.ratio_mode",v->config.ratio_mode);
        words.emplace_back("video.resc.config.pal_temporal_mode",v->config.pal_temporal_mode);
        words.emplace_back("video.resc.config.interlace_mode",v->config.interlace_mode);
        words.emplace_back("video.resc.config.flip_mode",v->config.flip_mode);
    }
    output=std::move(words);error.clear();return true;
}
bool capture(const Frozen& frozen,std::uint64_t generation,Words& output,std::string& error){
    if(!generation||!frozen||!frozen(generation))return fail(error,"video config requires actual same-generation CPU/RSX/FXO writer/lifetime freeze");
    std::array<Reader,2> readers;
    {auto& r=registry();std::lock_guard lock(r.mutex);
     if(r.ambiguous||!r.readers[0]||!r.readers[1])return fail(error,"video config exact native readers absent/ambiguous");
     readers=r.readers;}
    Words words={{"video.config.schema",1}};
    for(auto reader:readers){
        if(!frozen(generation))return fail(error,"video config frozen lease revoked before native read");
        Words family;
        if(!reader(family,error))return false;
        words.insert(words.end(),std::make_move_iterator(family.begin()),std::make_move_iterator(family.end()));
    }
    if(!frozen(generation))return fail(error,"video config frozen generation/writers/lifetimes changed during capture");
    output=std::move(words);error.clear();return true;
}
}
