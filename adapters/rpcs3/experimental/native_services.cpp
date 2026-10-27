// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_services.h"
#include "native_profile.h"
#include "native_scheduler.h"
#include "emucap_rpcs3_observation_guard.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/System.h"
#include "Emu/system_utils.hpp"
#include "Emu/IdManager.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "emucap_rpcs3_libio_state.h"
#include "emucap_rpcs3_game_state.h"
#include "emucap_rpcs3_small_metadata.h"
#include "emucap_rpcs3_service_counters.h"
#include <mutex>
namespace emucap_rpcs3::native_services {
namespace {
struct Registry {std::mutex mutex;GetLibio libio=nullptr;GetAvconf avconf=nullptr;bool ambiguous=false,prepared=false;Backing board;};
Registry& registry(){static auto* value=new Registry;return *value;}
}
void register_libio(GetLibio getter) {
  auto& r=registry();std::lock_guard lock(r.mutex);
  if(!getter||(r.libio&&r.libio!=getter)){r.ambiguous=true;return;}r.libio=getter;
}
void register_avconf(GetAvconf getter) {
  auto& r=registry();std::lock_guard lock(r.mutex);
  if(!getter||(r.avconf&&r.avconf!=getter)){r.ambiguous=true;return;}r.avconf=getter;
}
bool get_avconf(const ::avconf_manager*& output,std::string& error) {
  GetAvconf getter;
  {auto& r=registry();std::lock_guard lock(r.mutex);getter=r.avconf;if(r.ambiguous)getter=nullptr;}
  if(!getter){error="missing/ambiguous actual avconf FXO getter";return false;}
  return getter(output,error);
}
bool prepare_backings(std::string& error) {
  if(!native_profile::requested()){error.clear();return true;}
  native_profile::Receipt profile;if(!native_profile::read(profile,error))return false;
  const auto position=native_scheduler::checkpoint();
  if(!Emu.IsReady()||position.tick||position.actor){error="native backing registration requires cold controlled entry";return false;}
  // Identical pinned expression to board_storage::file_path in sys_game.cpp.
  // Registration happens outside capture, before Guest/HLE can touch storage.
  const auto actual=rpcs3::utils::get_hdd1_dir()+"/caches/board_storage.bin";
  auto& r=registry();std::lock_guard lock(r.mutex);
  if(!r.board.establish(actual,"sys_game.board_storage",error))return false;
  r.prepared=true;return true;
}
bool capture(const std::function<bool()>& frozen,uint64_t generation,Result& output,std::string& error) {
  native_profile::Receipt birth;
  observation_guard::Guard<&::rsx::get_current_renderer> guard(generation,frozen);
  if(!guard.check(error)||!native_profile::read(birth,error)||!guard.actual(error))return false;
  auto valid=[&]{
    native_profile::Receipt now;
    if(!guard.check(error)||!native_profile::read(now,error))return false;
    if(now!=birth){error="native service birth receipt changed";return false;}
    return guard.actual(error);
  };
  GetLibio getter;Backing board;
  {auto& r=registry();std::lock_guard lock(r.mutex);
   if(r.ambiguous||!r.prepared||!r.libio){error="native service getters/backings were not prepared before Guest entry";return false;}
   getter=r.libio;board=r.board;}
  const ::libio_sys_config* libio=nullptr;
  if(!guard.actual(error))return false;
  const bool got_libio=getter(libio,error);
  if(!guard.actual(error)||!got_libio||!valid())return false;
  std::vector<libio_state::PpuRef> ppus;
  std::vector<libio_state::QueueRef> queues;
  if(g_fxo->is_init<id_manager::id_map<named_thread<ppu_thread>>>())
    idm::select<named_thread<ppu_thread>>([&](u32 id,ppu_thread& ppu){ppus.push_back({&ppu,id});},idm::unlocked);
  if(g_fxo->is_init<id_manager::id_map<lv2_obj>>())
    idm::select<lv2_obj,lv2_event_queue>([&](u32 id,lv2_event_queue& queue){queues.push_back({&queue,id});},idm::unlocked);
  Result result;auto& words=result.words;
  auto append=[&](const char* prefix,const auto& state){
    words.emplace_back(std::string(prefix)+"words_count",state.words.size());
    for(const auto& word:state.words)words.emplace_back(std::string(prefix)+word.first,word.second);
  };
  auto family=[&](const char* name,const auto& state,std::string_view prefix){
    Projection projection;projection.family=name;
    for(const auto& word:state.words)
      if(prefix.empty()||word.first=="schema"||word.first.starts_with(prefix))projection.words.push_back(word);
    result.families.push_back(std::move(projection));
  };
  libio_state::State io;
  if(!libio_state::capture(libio,ppus,queues,{generation,true,true,true},io,error)||!valid())return false;
  append("libio.",io);
  family("libio_sys_config",io,"");
  game_state::State game;
  if(!game_state::capture({generation,true},[&](std::string_view path){return board.resolve(path);},game,error)||!valid())return false;
  append("game.",game);
  family("system_sw_version",game,"version.");family("board_storage",game,"board.");
  // Pinned writers: game_exec_data and EULA APIs are managed PPU/HLE calls;
  // EULA callbacks use Sysutil's guarded queue/local frames. Trophy's only
  // writer is sceNpTrophyCreateContext; HomeMenu reads under its real mutex.
  // This proves these OWN fields, never a global external-UI-idle contract.
  small_metadata::State small;
  if(!small_metadata::capture({generation,true},small,error)||!valid())return false;
  append("small_metadata.",small);
  family("game_exec_data",small,"exec.");family("sceNpEulaCallbacksRegistered",small,"eula.");family("current_trophy_name",small,"trophy.");
  // The PPU compiler counter is idle under the birth/static+finished-worker
  // proof. Config-event producers are the managed config-service PPU paths.
  service_counters::State counters;
  if(!service_counters::capture({generation,true,true},counters,error)||!valid())return false;
  append("service_counters.",counters);
  family("thread_index_allocator",counters,"thread_index_allocator.");family("service_event_id",counters,"service_event_id.");
  if(!guard.actual(error))return false;
  output=std::move(result);error.clear();return true;
}
}
