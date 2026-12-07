// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "native_spu_execution.h"
#include "native_scheduler.h"
#include <cstdio>
#include <stdexcept>
#include <vector>
#include <atomic>
namespace emucap_rpcs3::native_spu_opcode_state {
struct Pending {uint32_t actor;native_spu_execution::Completion completion;const void* frame;};
inline thread_local std::vector<Pending> pending;
inline std::atomic<size_t> active_frames{0};
inline size_t depth() noexcept{return pending.size();}
class Frame {
 uint32_t actor_;size_t entry_;bool active_;
public:
 explicit Frame(uint32_t actor):actor_(actor),entry_(pending.size()),active_(native_scheduler::enabled()){
  if(active_){pending.push_back({actor,native_spu_execution::Completion::completed,this});active_frames.fetch_add(1);}
 }
 Frame(const Frame&)=delete;
 Frame& operator=(const Frame&)=delete;
 ~Frame() noexcept {
  if(!active_)return;
  if(pending.size()<=entry_||pending[entry_].frame!=this) {
   std::fputs("corrupt Native SPU opcode frame during unwind\n",stderr);std::terminate();
  }
  // Ordinary C++ unwind only. Non-C++ escape is rejected before assembly in
  // this increment; no destructor is claimed to run across Native longjmp.
  const auto removed=pending.size()-entry_;pending.resize(entry_);active_frames.fetch_sub(removed);
 }
 static bool owns(uint32_t actor) noexcept {
  if(pending.size()!=1)return false;
  const auto& top=pending.back();const auto* actual=static_cast<const Frame*>(top.frame);
  return actual&&actual->active_&&actual->actor_==actor&&actual->entry_==0&&top.actor==actor;
 }
 native_spu_execution::Completion finish(){
  if(!active_)return native_spu_execution::Completion::completed;
  if(pending.size()!=entry_+1||pending.back().frame!=this||pending.back().actor!=actor_)
   throw std::runtime_error("Native SPU completion has outstanding nested frame");
  const auto result=pending.back().completion;pending.pop_back();active_frames.fetch_sub(1);active_=false;return result;
 }
};
inline void mark(uint32_t actor,native_spu_execution::Completion completion) {
 if(!native_scheduler::enabled())return;
 if(pending.empty()||pending.back().actor!=actor)throw std::runtime_error("SPU completion outside actual Native frame");
 pending.back().completion=completion;
}
inline void reject_nested_fast_call() {
 if(native_scheduler::enabled()&&!pending.empty())
  throw std::runtime_error("unbound nested Native SPU fast_call before register/LS mutation");
}
}
