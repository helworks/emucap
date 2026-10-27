// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "emucap_rpcs3_debug_workers_idle.h"
#include "emucap_rpcs3.h"
#ifndef EMUCAP_DEBUG_WORKERS_TEST
#include "Emu/system_config.h"
#endif
#include <array>
#include <cstdlib>
#include <map>
#include <mutex>
namespace emucap_rpcs3::debug_workers_idle {
namespace {
struct Birth {Config config;bool disabled=false,entered=false,violated=false;};
struct Registry {std::mutex mutex;std::map<std::pair<Family,const void*>,Birth> births;std::array<Reader,2> readers{};bool ambiguous=false;};
Registry& registry(){static Registry r;return r;}
bool off(const Config& c){return !c.ppu_prof&&!c.spu_prof&&!c.spu_debug;}
bool fail(std::string& error,const char* why){error=why;return false;}
[[noreturn]] void unsupported(const char* why){fmt::throw_exception("private debug-workers-idle unsupported: %s",why);}
void config_words(Words& words,const std::string& prefix,const Config& c){
    words.emplace_back(prefix+"ppu_prof",c.ppu_prof);words.emplace_back(prefix+"spu_prof",c.spu_prof);words.emplace_back(prefix+"spu_debug",c.spu_debug);
    words.emplace_back(prefix+"gdb_server.length",c.gdb_server.size());
    for(std::size_t i=0;i<c.gdb_server.size();++i)words.emplace_back(prefix+"gdb_server.byte."+std::to_string(i),static_cast<unsigned char>(c.gdb_server[i]));
}
}
bool selected(){
    static const bool policy=[] {
        const auto* core=std::getenv("EMUCAP_RPCS3_NATIVE_SCHEDULER");
        const auto* idle=std::getenv("EMUCAP_RPCS3_DEBUG_WORKERS_IDLE");
        return core&&idle&&std::string_view(core)=="development-static-ppu"&&std::string_view(idle)=="disabled-from-birth-v1";
    }();return policy;
}
#ifndef EMUCAP_DEBUG_WORKERS_TEST
Config current_config(){return {g_cfg.core.ppu_prof.get(),g_cfg.core.spu_prof.get(),g_cfg.core.spu_debug.get(),g_cfg.misc.gdb_server.to_string()};}
#endif
void born(Family family,const void* object){
    if(!selected())return;
    auto config=current_config();auto& r=registry();std::lock_guard lock(r.mutex);
    const bool disabled=selected()&&off(config);
    const auto [it,inserted]=r.births.emplace(std::make_pair(family,object),Birth{std::move(config),disabled});
    if(!inserted)it->second.violated=true;
}
void destroyed(Family family,const void* object){auto& r=registry();std::lock_guard lock(r.mutex);r.births.erase({family,object});}
bool enter(Family family,const void* object,bool actual){
    if(!selected())return false;
    const auto config=current_config();bool valid=false;
    {auto& r=registry();std::lock_guard lock(r.mutex);auto it=r.births.find({family,object});
     if(it!=r.births.end()){
        valid=actual&&it->second.disabled&&!it->second.entered&&!it->second.violated&&off(config)&&config==it->second.config;
        if(valid)it->second.entered=true;else it->second.violated=true;
     }}
    if(!valid)unsupported("birth config/actual native entry not proven");
    return true;
}
void profiler_producer(const void* object){
    if(!selected())return;
    {auto& r=registry();std::lock_guard lock(r.mutex);auto it=r.births.find({Family::profiler,object});if(it!=r.births.end())it->second.violated=true;}
    unsupported("profiling registration/flush attempted while disabled");
}
void debug_attempt(){
    if(!selected())return;
    {auto& r=registry();std::lock_guard lock(r.mutex);for(auto& [key,birth]:r.births)if(key.first==Family::gdb)birth.violated=true;}
    unsupported("debug pause/exception attempted while GDB disabled");
}
void register_reader(Family family,Reader reader){
    auto& r=registry();std::lock_guard lock(r.mutex);auto i=static_cast<std::uint32_t>(family);
    if(i>=r.readers.size()||!reader){r.ambiguous=true;return;}
    if(r.readers[i]&&r.readers[i]!=reader){r.ambiguous=true;return;}r.readers[i]=reader;
}
bool project(Family family,bool initialized,const void* object,NativeState state,const Retained& retained,Words& output,std::string& error){
    if(family!=Family::profiler&&family!=Family::gdb)return fail(error,"unknown debug worker family");
    if(!selected())return fail(error,"debug worker policy unknown/not opted in");
    const auto config=current_config();
    if(!off(config)||config.gdb_server.size()>4096)return fail(error,"debug worker current config is not the bounded disabled profile");
    const std::string prefix=family==Family::profiler?"debug.profiler.":"debug.gdb.";
    if(!initialized&&object)return fail(error,"debug worker contradicts FXO lifetime phase");
    Words words={{prefix+"fxo_initialized",initialized},{prefix+"present",object!=nullptr}};
    if(object){
        Birth birth;
        {auto& r=registry();std::lock_guard lock(r.mutex);auto it=r.births.find({family,object});
         if(it==r.births.end())return fail(error,"debug worker native birth identity absent");birth=it->second;}
        if(!birth.disabled||!birth.entered||birth.violated||birth.config!=config)
            return fail(error,"debug worker disabled-from-birth/current config or actual entry not proven");
        if(state.state!=static_cast<std::uint32_t>(thread_state::finished)||!state.os_born||state.tasks||state.control_pending)
            return fail(error,"debug worker not actually finished or native task/control queue nonempty");
        if(!retained.idle)return fail(error,"debug worker retains CPU refs/registered IDs/samples/sockets/debug state");
        config_words(words,prefix+"birth.",birth.config);
        words.emplace_back(prefix+"disabled_from_birth",1);words.emplace_back(prefix+"actual_entry",1);
        words.emplace_back(prefix+"finished",1);words.emplace_back(prefix+"tasks_present",state.tasks);
        for(const auto& [key,value]:retained.words)words.emplace_back(prefix+key,value);
    }
    output=std::move(words);error.clear();return true;
}
bool capture(const Frozen& frozen,std::uint64_t generation,Words& output,std::string& error){
    const auto* pause=emucap_rpcs3_pause_coordinator();
    const auto retained=[&]{
        if(!generation||!frozen||!pause||emucap_rpcs3_pause_coordinator()!=pause||!pause->is_quiescent(generation))return false;
        const bool verified=frozen(generation);
        // A verifier can revoke the actual generation or replace the coordinator
        // while returning true. Recheck after every callback, including the last.
        return emucap_rpcs3_pause_coordinator()==pause&&pause->is_quiescent(generation)&&verified;
    };
    if(!retained())return fail(error,"debug workers require actual frozen coordinator/generation/writers/lifetimes");
    if(!selected())return fail(error,"debug worker policy unknown/not opted in");
    auto config=current_config();if(!off(config)||config.gdb_server.size()>4096)return fail(error,"debug workers require all three native profiling flags OFF");
    std::array<Reader,2> readers;
    {auto& r=registry();std::lock_guard lock(r.mutex);if(r.ambiguous||!r.readers[0]||!r.readers[1])return fail(error,"exact debug worker readers absent/ambiguous");readers=r.readers;}
    Words words={{"debug_workers.schema",1},{"debug_workers.policy.disabled_from_birth",1}};config_words(words,"debug_workers.current.",config);
    for(auto reader:readers){if(!retained())return fail(error,"debug worker coordinator/generation/lifetime lease revoked");Words family;if(!reader(family,error))return false;words.insert(words.end(),family.begin(),family.end());}
    if(!retained()||current_config()!=config)return fail(error,"debug worker freeze/config changed during observation");
    output=std::move(words);error.clear();return true;
}
}
