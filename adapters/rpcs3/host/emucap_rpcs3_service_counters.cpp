// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_service_counters.h"
#include "emucap_rpcs3.h"
namespace emucap_rpcs3::service_counters {
namespace {
bool fail(std::string& error,const char* why){error=why;return false;}
bool same_boundary(const FrozenBoundary& b,const PauseCoordinator* initial,std::string& error) {
  if(emucap_rpcs3_pause_coordinator()!=initial)
    return fail(error,"service counter coordinator identity changed during capture");
  return valid_boundary(b,error);
}
}
bool valid_boundary(const FrozenBoundary& b,std::string& error) {
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!b.fxo_cpu_loader_service_lifetimes_pinned||
      !pause||!pause->is_quiescent(b.generation))
    return fail(error,"service counters require actual same-generation quiescence and full FXO/CPU/loader/service lifetime and writer exclusion");
  return true;
}
bool project(const View& view,const FrozenBoundary& b,State& output,std::string& error) {
  const auto* initial=emucap_rpcs3_pause_coordinator();
  if(!valid_boundary(b,error))return false;
  if((!view.thread_index_present&&view.thread_index)||
      (!view.service_event_id_present&&view.next_service_event_id))
    return fail(error,"absent native service counter cannot retain a value");
  State state;
  auto word=[&](std::string key,std::uint64_t value){state.words.emplace_back(std::move(key),value);};
  word("schema",0x535256434e545201ull);
  word("thread_index_allocator.present",view.thread_index_present);
  if(view.thread_index_present)word("thread_index_allocator.index",view.thread_index);
  word("service_event_id.present",view.service_event_id_present);
  if(view.service_event_id_present)word("service_event_id.next_id",view.next_service_event_id);
  if(!same_boundary(b,initial,error))return false;
  output=std::move(state);error.clear();return true;
}
bool capture(const FrozenBoundary& b,State& output,std::string& error) {
  const auto* initial=emucap_rpcs3_pause_coordinator();
  if(!valid_boundary(b,error))return false;
  View view;
  if(!observe_ppu(b,view,error)||!same_boundary(b,initial,error)||
      !observe_config(b,view,error)||!same_boundary(b,initial,error))return false;
  State captured;
  if(!project(view,b,captured,error)||!same_boundary(b,initial,error))return false;
  output=std::move(captured);error.clear();return true;
}
}
