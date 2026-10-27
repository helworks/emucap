// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "emucap_rpcs3_content_permission.h"
#include "emucap_rpcs3.h"
#include "Loader/PSF.h"
#include "util/init_mutex.hpp"
#include <mutex>
namespace emucap_rpcs3::content_permission {
namespace {
bool fail(std::string& error,const char* why){error=why;return false;}
struct Registry {std::mutex mutex;Reader reader=nullptr;bool ambiguous=false;};
Registry& registry(){static Registry r;return r;}
struct Guard {
    const FrozenBoundary& b;const VerifyDependencies& dependencies;
    const PauseCoordinator* pause=emucap_rpcs3_pause_coordinator();
    bool actual() const {return b.generation&&pause&&emucap_rpcs3_pause_coordinator()==pause&&pause->is_quiescent(b.generation);}
    bool checkpoint(std::string& error) const {
        if(!b.all_writers_excluded||!b.fxo_lifetimes||!b.vfs_lifetimes||!b.loader_ui_producer_lifetimes||!dependencies||!actual())
            return fail(error,"content permission requires actual frozen generation and retained FXO/VFS/loader/UI/producers");
        const auto work=dependencies(b.generation,error);
        if(!actual())return fail(error,"content permission actual coordinator/generation revoked inside dependency verifier");
        if(work!=Work::idle)return fail(error,"content permission dependency work pending/detached/unknown");
        return true;
    }
};
void bytes(Words& words,const std::string& prefix,std::string_view value){
    words.emplace_back(prefix+".length",value.size());
    for(std::size_t i=0;i<value.size();++i)words.emplace_back(prefix+".byte."+std::to_string(i),static_cast<unsigned char>(value[i]));
}
bool path(Words& words,const std::string& prefix,PathRole role,const std::string& native,const Guard& guard,const ResolveRegisteredPath& resolve,std::string& error){
    words.emplace_back(prefix+".present",!native.empty());if(native.empty())return true;
    if(!resolve||!guard.checkpoint(error))return fail(error,"content permission nonempty path lacks registered resolver/retained lease");
    PathProof proof;const bool known=resolve(guard.b.generation,role,native,proof,error);
    if(!guard.actual())return fail(error,"content permission actual coordinator/generation revoked inside path resolver");
    if(!known||proof.role!=role||!proof.logical_id||proof.guest_path.empty()||(proof.backing!=Backing::known_absent&&proof.backing!=Backing::materialized))
        return fail(error,"content permission path/backing has no complete registered logical/VFS proof");
    if(proof.backing==Backing::known_absent&&(proof.entry_count||proof.byte_count||proof.tree_sha256!=std::array<std::uint8_t,32>{}))
        return fail(error,"content permission absent backing contradicts retained contents");
    words.emplace_back(prefix+".logical_id",proof.logical_id);bytes(words,prefix+".guest_path",proof.guest_path);
    words.emplace_back(prefix+".backing",static_cast<std::uint32_t>(proof.backing));
    if(proof.backing==Backing::materialized){
        words.emplace_back(prefix+".entry_count",proof.entry_count);words.emplace_back(prefix+".byte_count",proof.byte_count);
        for(std::size_t i=0;i<proof.tree_sha256.size();++i)words.emplace_back(prefix+".tree_sha256.byte."+std::to_string(i),proof.tree_sha256[i]);
    }
    return true;
}
bool fields(const View& view,const Guard& guard,const ResolveRegisteredPath& resolve,State& state,std::string& error){
    if(view.presence!=Presence::fxo_uninitialized&&view.presence!=Presence::absent&&view.presence!=Presence::present)
        return fail(error,"content permission unknown native FXO phase");
    auto& words=state.words;words={{"content_permission.schema",1},{"content_permission.fxo_initialized",view.presence!=Presence::fxo_uninitialized},{"content_permission.present",view.presence==Presence::present}};
    if(view.presence!=Presence::present){
        if(!view.dir.empty()||!view.temp.empty()||!view.sfo.empty()||view.init!=InitPhase::unknown||view.can_create||view.exists||view.mode)
            return fail(error,"content permission absence contradicts native fields");
        return true;
    }
    if(view.init!=InitPhase::uninitialized&&view.init!=InitPhase::initialized)return fail(error,"content permission init mutex busy/unknown");
    if(view.mode>4)return fail(error,"content permission unknown native check mode");
    bytes(words,"content_permission.dir",view.dir);
    words.emplace_back("content_permission.init.initialized",view.init==InitPhase::initialized);
    words.emplace_back("content_permission.can_create",view.can_create);words.emplace_back("content_permission.exists",view.exists);words.emplace_back("content_permission.mode",view.mode);
    words.emplace_back("content_permission.sfo.count",view.sfo.size());
    for(std::size_t i=0;i<view.sfo.size();++i){const auto& entry=view.sfo[i];
        if(i&&!(view.sfo[i-1].key<entry.key))return fail(error,"content permission PSF registry not complete unique native key order");
        if(entry.type!=static_cast<u16>(psf::format::array)&&entry.type!=static_cast<u16>(psf::format::string)&&entry.type!=static_cast<u16>(psf::format::integer))
            return fail(error,"content permission unknown PSF entry type");
        const auto prefix="content_permission.sfo."+std::to_string(i);bytes(words,prefix+".key",entry.key);
        words.emplace_back(prefix+".type",entry.type);words.emplace_back(prefix+".max_size",entry.max_size);words.emplace_back(prefix+".integer",entry.integer);
        bytes(words,prefix+".stored_bytes",entry.bytes);
    }
    return path(words,"content_permission.dir",PathRole::directory,view.dir,guard,resolve,error)&&path(words,"content_permission.temp",PathRole::temporary,view.temp,guard,resolve,error);
}
}
InitPhase NativeAccess::mutex(const stx::init_mutex& native){
    const auto state=native.m_state.load();
    if(!state)return InitPhase::uninitialized;
    return state==native.c_init_bit?InitPhase::initialized:InitPhase::busy;
}
PsfEntry NativeAccess::entry(const std::string& key,const psf::entry& native){
    return {key,static_cast<u16>(native.m_type),native.m_max_size,native.m_value_integer,native.m_value_string};
}
void register_reader(Reader reader){auto& r=registry();std::lock_guard lock(r.mutex);if(!reader||(r.reader&&r.reader!=reader)){r.ambiguous=true;return;}r.reader=reader;}
bool project(const View& view,const FrozenBoundary& b,const VerifyDependencies& dependencies,const ResolveRegisteredPath& resolve,State& output,std::string& error){
    const Guard guard{b,dependencies};if(!guard.checkpoint(error))return false;
    State state;if(!fields(view,guard,resolve,state,error)||!guard.checkpoint(error))return false;
    output=std::move(state);error.clear();return true;
}
bool capture(const FrozenBoundary& b,const VerifyDependencies& dependencies,const ResolveRegisteredPath& resolve,State& output,std::string& error){
    const Guard guard{b,dependencies};if(!guard.checkpoint(error))return false;
    Reader reader;{auto& r=registry();std::lock_guard lock(r.mutex);if(r.ambiguous||!r.reader)return fail(error,"content permission exact native reader missing/ambiguous");reader=r.reader;}
    View view;if(!reader(view,error)||!guard.checkpoint(error))return false;
    State state;if(!fields(view,guard,resolve,state,error)||!guard.checkpoint(error))return false;
    output=std::move(state);error.clear();return true;
}
}
