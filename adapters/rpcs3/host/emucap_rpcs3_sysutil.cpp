// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_sysutil.h"
#include "emucap_rpcs3.h"
#include <atomic>
namespace emucap_rpcs3::sysutil {
namespace {
std::atomic<std::uint64_t> dispatches{0};
bool fail(std::string& error,const char* why){error=why;return false;}
void word(State& state,std::string key,std::uint64_t value){state.words.emplace_back(std::move(key),value);}
}
DispatchCall::DispatchCall(){dispatches.fetch_add(1,std::memory_order_acq_rel);}
DispatchCall::~DispatchCall(){dispatches.fetch_sub(1,std::memory_order_acq_rel);}
std::uint64_t active_dispatches(){return dispatches.load(std::memory_order_acquire);}
bool valid_boundary(const FrozenBoundary& b,std::string& error){
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!pause||!pause->is_quiescent(b.generation))
    return fail(error,"sysutil requires actual same-generation FXO/CPU/auxiliary writer exclusion");
  return true;
}
bool project(const View& view,const FrozenBoundary& b,State& output,std::string& error){
  if(!valid_boundary(b,error))return false;
  if(view.active_dispatch_calls)return fail(error,"sysutil has a native callback frame with unrepresented local FIFO/closure");
  if(view.registered_pending)return fail(error,"sysutil has pending opaque callback closures");
  if(view.abort_queues.size()>4096)return fail(error,"sysutil abort handle inventory exceeds bound");
  for(bool pending:view.abort_queues)if(pending)return fail(error,"sysutil retains opaque callback abort handles");
  State state;word(state,"schema",0x5359535554494c01ull);word(state,"version",1);
  word(state,"present",view.present);word(state,"callback_id_assigner",view.callback_id_assigner);
  word(state,"active_dispatch_calls",view.active_dispatch_calls);word(state,"registered_pending",view.registered_pending);
  word(state,"draw_started",view.draw_started);word(state,"read_counter",view.read_counter);
  for(std::size_t i=0;i<view.dispatchers.size();++i){
    const auto key="dispatcher."+std::to_string(i);
    word(state,key+".event",view.dispatchers[i].event_code);word(state,key+".function",view.dispatchers[i].function);
  }
  for(std::size_t i=0;i<view.callbacks.size();++i){
    const auto key="callback."+std::to_string(i);
    word(state,key+".function",view.callbacks[i].function);word(state,key+".userdata",view.callbacks[i].user_data);
  }
  word(state,"abort_queues.count",view.abort_queues.size());
  for(std::size_t i=0;i<view.abort_queues.size();++i)word(state,"abort_queue."+std::to_string(i),view.abort_queues[i]);
  if(!valid_boundary(b,error))return false;
  output=std::move(state);error.clear();return true;
}
}
