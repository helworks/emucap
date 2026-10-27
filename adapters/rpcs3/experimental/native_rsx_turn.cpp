// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_rsx_turn.h"
#include "native_scheduler.h"
#include "emucap_rpcs3_observation_guard.h"
#include "emucap_rpcs3_fifo_state.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/lv2/sys_sync.h"
#include "Emu/Cell/lv2/sys_rsx.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/RSX/RSXFIFO.h"
#include "Emu/Memory/vm.h"
#include "Emu/System.h"
#include "Emu/system_config.h"
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <chrono>
#include <stdexcept>

namespace emucap_rpcs3::native_rsx_turn {
namespace {
using Words=std::vector<std::pair<std::string,uint64_t>>;
struct Task {
  uint64_t epoch=0,source=0,deadline=0;
  std::function<bool()> enter,leave;
  bool bootstrap=false,started=false,done=false,ok=false;
  std::string error;
};
std::mutex mutex;
std::condition_variable cv;
::rsx::thread* native_owner=nullptr;
thread_base* native_thread=nullptr;
std::shared_ptr<Task> pending,active;
std::thread::id owner_thread;
bool observed=false,booted=false,parked=false,cancelled=false,finished=false,packet_boundary=false;
bool cache_defined=true,cache_filling=false;
const ::rsx::FIFO::FIFO_control* filling_fifo=nullptr;
uint64_t next_epoch=0,completed_turns=0,packets=0,commands=0;
uint32_t raw_get=0,raw_put=0,internal_get=0,remaining_args=0;
Stop last_stop=Stop::none;
Words last_fifo;
// Caller holds the mailbox mutex. A never-entered task may be cancelled; an
// actual started delegate MUST remain retained until that owner leaves it.
void close_unstarted(const char* reason) {
  finished=true;
  if(pending&&!pending->started) {
    pending->ok=false;pending->error=reason;pending->done=true;pending.reset();
  }
  cv.notify_all();
}
bool stopping(const ::rsx::thread& owner) {
  return owner.is_stopped()||!owner.rsx_thread_running;
}
bool trusted_turn(const ::rsx::thread& owner,const ::rsx::FIFO::FIFO_control& fifo,
                  fifo_state::ActualStamp& output,std::string& error) noexcept {
  std::shared_ptr<Task> turn;
  {
    std::lock_guard lock(mutex);
    if(native_owner!=&owner||owner_thread!=std::this_thread::get_id()||!active||
       !packet_boundary||!cache_defined||cache_filling||stopping(owner)||
       owner.fifo_ctrl.get()!=&fifo||cancelled) {
      error="RSX actual turn/packet frame is not retained";return false;
    }
    turn=active;
  }
  // Independent actual Core query, not the producer's arbitrary verifier.
  native_scheduler::CoreTurn actual{};
  if(!native_scheduler::read_actual_delegate(actual)||actual.source!=turn->source||
     actual.domain!=3||actual.event_id!=turn->epoch||actual.deadline!=turn->deadline) {
    error="RSX actual Core delegate has been revoked";return false;
  }
  {
    std::lock_guard lock(mutex);
    if(active!=turn||!packet_boundary||!cache_defined||cache_filling||stopping(owner)||cancelled) {error="RSX actual turn changed during query";return false;}
  }
  output={turn->epoch,actual.source,actual.domain,actual.event_id,actual.deadline,
          actual.tick,actual.sequence,true,true};
  error.clear();return true;
}
bool snapshot(::rsx::thread& owner,std::string& error) {
  std::shared_ptr<Task> turn;
  {
    std::lock_guard lock(mutex);
    if(!active||!cache_defined||cache_filling||stopping(owner)||
       (native_thread&&native_thread->emucap_peek_state()>=thread_state::aborting)) {
      error="RSX stopped or incomplete native FIFO cache fill";return false;
    }
    turn=active;packet_boundary=true;
  }
  fifo_state::State state;
  fifo_state::Boundary boundary;
  boundary.turn_epoch=turn->epoch;
  boundary.verify_owner_turn=[turn](const auto& who,const auto& fifo,uint64_t epoch,std::string& reason) {
    fifo_state::ActualStamp actual;
    return epoch==turn->epoch&&trusted_turn(who,fifo,actual,reason);
  };
  const bool ok=fifo_state::capture(owner,boundary,state,error);
  {
    std::lock_guard lock(mutex);packet_boundary=false;
    if(ok) {
      last_fifo=std::move(state.words);
      raw_get=owner.ctrl->get.load();raw_put=owner.ctrl->put.load();
      internal_get=owner.fifo_ctrl->get_pos();remaining_args=owner.fifo_ctrl->get_remaining_args_count();
    }
  }
  return ok;
}
std::shared_ptr<Task> await_task(::rsx::thread& owner) {
  for(;;) {
    // Independent external pause must be serviced even without a work permit.
    // No local tasks/FIFO/backend service is hidden in this host-only poll.
    if(owner.external_interrupt_lock)owner.wait_pause();
    std::shared_ptr<Task> work;
    {
      std::unique_lock lock(mutex);
      parked=true;
      if(owner.is_stopped()||(native_thread&&native_thread->emucap_peek_state()>=thread_state::aborting)) {
        close_unstarted("actual RSX owner stopped before entering queued turn");return {};
      }
      if(!cancelled&&pending) {work=pending;pending.reset();parked=false;work->started=true;}
      else {cv.wait_for(lock,std::chrono::milliseconds(1));continue;}
    }
    if(!work->enter()) {
      std::lock_guard lock(mutex);work->error="RSX delegate entry rejected";work->done=true;cv.notify_all();continue;
    }
    {
      std::lock_guard lock(mutex);active=work;
    }
    return work;
  }
}
void finish(::rsx::thread& owner,Stop reason,bool ok,std::string error={}) {
  std::shared_ptr<Task> work;
  {std::lock_guard lock(mutex);work=active;}
  if(!work)return;
  if(ok&&owner.fifo_ctrl)ok=snapshot(owner,error);
  if(ok&&reason==Stop::idle) {
    std::lock_guard lock(mutex);
    for(const auto& word:last_fifo)if(word.first=="memwatch.addr"&&word.second)reason=Stop::self_jump;
  }
  const bool returned=work->leave();
  {
    std::lock_guard lock(mutex);
    work->ok=ok&&returned;work->error=std::move(error);work->done=true;
    if(work->ok)++completed_turns;
    last_stop=work->ok?reason:Stop::unsupported;
    active.reset();packet_boundary=false;parked=true;
  }
  cv.notify_all();
}
}
bool enabled() {
  static const bool value=[] {
    const char* text=std::getenv("EMUCAP_RPCS3_RSX_TURNS");
    return text&&std::strcmp(text,"development-packet-v1")==0;
  }();
  return value&&native_scheduler::enabled();
}
bool bootstrap_gate(::rsx::thread& owner) {
  if(!enabled())return true;
  if(get_current_cpu_thread()!=&owner)return false;
  fifo_state::register_actual_turn_reader(trusted_turn);
  {
    std::lock_guard lock(mutex);
    if(observed&&native_owner!=&owner)return false;
    native_owner=&owner;native_thread=thread_ctrl::get_current();owner_thread=std::this_thread::get_id();observed=true;parked=true;
  }
  cv.notify_all();
  return bool(await_task(owner));
}
void owner_frame(::rsx::thread& owner,std::function<void()> native_body) {
  std::string error;
  try {native_body();}
  catch(const std::exception& ex){error=ex.what();}
  catch(...){error="native RSX on_task frame threw";}
  bool started;
  {std::lock_guard lock(mutex);started=bool(active);}
  if(started)finish(owner,Stop::unsupported,false,error.empty()?"native RSX frame returned before closing its turn":error);
  {
    std::lock_guard lock(mutex);close_unstarted("native RSX owner frame returned");
  }
  // Failed Native frames can have skipped cleanup in -fno-exceptions code.
  // Never resume Guest work or publish a successful device completion here.
  if(!error.empty())std::fprintf(stderr,"[emucap-rsx-turn] unsupported native frame: %s\n",error.c_str());
  while(!owner.is_stopped()) {
    if(owner.external_interrupt_lock)owner.wait_pause();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}
bool run_owner(::rsx::thread& owner,std::function<bool()> iteration) {
  if(!enabled())return false;
  {
    std::lock_guard lock(mutex);booted=true;
  }
  // Native bootstrap, including FIFO creation and actual VBlank-worker birth,
  // has run on this actual owner under the first delegate from bootstrap_gate.
  finish(owner,Stop::bootstrap,true);
  while(!owner.is_stopped()) {
    auto work=await_task(owner);if(!work)break;
    bool ok=true;std::string error;
    try {
      // Unlike a host-only state peek, this native API executes queued work.
      // It is deliberately INSIDE this actual Core delegate, outside our mutex.
      if(thread_ctrl::state()==thread_state::aborting||stopping(owner)||!iteration()) {
        ok=false;error="RSX native iteration stopped";
      }
      // Native fetch can return normally after stop with a published cache
      // size but an unfinished prefix. Neither return nor sync_get proves it.
      if(stopping(owner)||(native_thread&&native_thread->emucap_peek_state()>=thread_state::aborting)) {
        ok=false;error="RSX native iteration stopped after FIFO work";
      }
      {std::lock_guard lock(mutex);if(cache_filling||!cache_defined) {
        ok=false;error="RSX native FIFO cache fill did not complete";
      }}
    } catch(const std::exception& ex) {ok=false;error=ex.what();}
      catch(...) {ok=false;error="RSX native iteration threw";}
    Stop reason=Stop::quantum;
    if(ok) {
      const auto remainder=owner.fifo_ctrl->get_remaining_args_count();
      if(owner.performance_counters.state==::rsx::FIFO::state::spinning)reason=Stop::self_jump;
      else if(remainder)reason=Stop::waiting_arguments;
      else if(owner.fifo_ctrl->get_pos()==(owner.ctrl->put.load()&~3u))reason=Stop::idle;
    }
    finish(owner,reason,ok,std::move(error));
    // On failure the source cancels the private profile. Await native teardown
    // with no work permit; do not restart on_task or fabricate a device return.
  }
  {std::lock_guard lock(mutex);close_unstarted("actual RSX owner loop exited");}
  return true;
}
void command(::rsx::thread& owner,uint32_t cmd) {
  if(!enabled())return;
  std::lock_guard lock(mutex);
  if(!active||native_owner!=&owner||owner_thread!=std::this_thread::get_id())
    throw std::runtime_error("RSX command consumed without actual Core turn");
  ++commands;
  if(!(cmd&(0xffff0000u|RSX_METHOD_NON_METHOD_CMD_MASK)))++packets;
}
void cache_fill_begin(const ::rsx::FIFO::FIFO_control& fifo) {
  if(!enabled())return;
  std::lock_guard lock(mutex);
  if(!active||!native_owner||native_owner->fifo_ctrl.get()!=&fifo||
     owner_thread!=std::this_thread::get_id()||cache_filling)
    throw std::runtime_error("RSX cache fill without actual owner turn");
  cache_defined=false;cache_filling=true;filling_fifo=&fifo;
}
void cache_fill_complete(const ::rsx::FIFO::FIFO_control& fifo) {
  if(!enabled())return;
  std::lock_guard lock(mutex);
  if(!active||filling_fifo!=&fifo||!cache_filling||
     owner_thread!=std::this_thread::get_id())
    throw std::runtime_error("RSX cache fill completion without matching fill");
  cache_defined=true;cache_filling=false;filling_fifo=nullptr;
}
void require_label(::rsx::thread& owner,uint32_t address,uint32_t expected) {
  if(!enabled())return;
  if(get_current_cpu_thread()!=&owner||!vm::check_addr(address,vm::page_readable,4)||
     +vm::_ref<be_t<u32>>(address)!=expected)
    throw std::runtime_error("RSX packet-v1 unresolved label requires PPU handback; unsupported before native host wait");
}
bool prepare(ppu_thread& source,std::optional<uint64_t>& epoch,std::string& error) {
  epoch.reset();if(!enabled())return true;
  // The instruction hook also runs inside Native fast_call. A ret boundary
  // belongs to that caller's unwind; check_state() legitimately returns true
  // there and must not turn it into a failed GPU transaction/Core cancellation.
  if(source.is_stopped()||(source.state & cpu_flag::ret))return true;
  auto* owner=::rsx::get_current_renderer();
  if(!owner||!owner->rsx_thread_running||!owner->ctrl)return true;
  if(g_cfg.video.multithreaded_rsx||g_cfg.video.driver_wakeup_delay||g_cfg.core.rsx_fifo_accuracy!=rsx_fifo_mode::atomic) {
    error="RSX turn profile requires single owner, zero wake delay, atomic FIFO fetch";return false;
  }
  lv2_obj::prepare_for_sleep(source);
  SafeWait startup;
  if(!startup){error="RSX startup SafeWait entry rejected";return false;}
  {
    std::unique_lock lock(mutex);
    while(!cancelled&&!finished&&!(observed&&native_owner==owner)&&!owner->is_stopped())
      cv.wait_for(lock,std::chrono::milliseconds(1));
  }
  if(!startup.finish()){error="RSX startup SafeWait return rejected";return false;}
  bool no_work=false;
  {
    std::lock_guard lock(mutex);
    if(cancelled||finished||owner->is_stopped()||pending||active){error="RSX source overlaps another turn or stopped owner";return false;}
    if(booted&&owner->ctrl->get.load()==(owner->ctrl->put.load()&~3u)&&
       remaining_args==0&&last_stop!=Stop::self_jump&&owner->new_get_put==umax&&
       native_thread&&!native_thread->emucap_has_pending_tasks())no_work=true;
    else epoch=++next_epoch;
  }
  // prepare_for_sleep withdrew native VM/counter state even for an idle poll.
  // Restore it outside ALL broker/native locks before continuing the owner.
  if(no_work) {
    if(native_scheduler::can_reacquire(source))source.check_state();
    // Native return/stop can arrive while restoring its own counter. The
    // decoder/fast_call must process it; no GPU event failed in this branch.
    error.clear();return true;
  }
  error.clear();return true;
}
bool deliver(ppu_thread& source,uint64_t epoch,uint64_t deadline,
             const std::function<bool()>& enter,const std::function<bool()>& leave,std::string& error) {
  auto work=std::make_shared<Task>();work->epoch=epoch;work->source=source.id;work->deadline=deadline;
  work->enter=enter;work->leave=leave;
  lv2_obj::prepare_for_sleep(source);
  SafeWait wait;if(!wait)return false;
  {
    std::unique_lock lock(mutex);
    if(cancelled||finished||!native_owner||native_owner->is_stopped()||pending||active||epoch!=next_epoch) {
      error="RSX logical mailbox mismatch or actual owner stopped";return false;
    }
    work->bootstrap=!booted;pending=work;cv.notify_all();
    while(!work->done) {
      if(!work->started&&(native_owner->is_stopped()||
         (native_thread&&native_thread->emucap_peek_state()>=thread_state::aborting)))
        close_unstarted("actual RSX owner stopped before accepting queued turn");
      if(!work->done)cv.wait_for(lock,std::chrono::milliseconds(1));
    }
  }
  if(!wait.finish()||!work->ok){error=work->error.empty()?"RSX logical turn cancelled":work->error;return false;}
  return true;
}
Words semantic_words() {
  std::lock_guard lock(mutex);
  Words words{{"rsx_turn.schema",1},{"rsx_turn.enabled",enabled()},{"rsx_turn.owner_parked",parked},
    {"rsx_turn.turn_inflight",bool(active||pending)},{"rsx_turn.completed_turns",completed_turns},
    {"rsx_turn.packets",packets},{"rsx_turn.commands",commands},{"rsx_turn.last_stop_kind",uint64_t(last_stop)},
    {"rsx_turn.internal_get",internal_get},{"rsx_turn.raw_get",raw_get},{"rsx_turn.raw_put",raw_put},
    {"rsx_turn.remaining_args",remaining_args},{"rsx_turn.last_epoch",next_epoch}};
  for(const auto& word:last_fifo)words.emplace_back("rsx_turn.fifo."+word.first,word.second);
  return words;
}
bool capture(uint64_t generation,const std::function<bool()>& frozen,Words& output,std::string& error) {
  if(!enabled())return true;
  observation_guard::Guard<&::rsx::get_current_renderer> guard(generation,frozen);
  if(!guard.check(error))return false;
  auto words=semantic_words();
  if(!guard.check(error))return false;
  for(auto& word:words)word.first="observation."+word.first;
  output=std::move(words);return true;
}
void cancel() {
  std::lock_guard lock(mutex);cancelled=true;
  if(pending&&!pending->started){pending->done=true;pending->ok=false;pending.reset();}
  cv.notify_all();
}
}
