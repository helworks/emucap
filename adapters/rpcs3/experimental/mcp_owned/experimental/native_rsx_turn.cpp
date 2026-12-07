// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_cpu_source.h"
#include "native_rsx_turn.h"
#ifdef EMUCAP_RPCS3_COLD_CONTROLLER
#include "cold_controller.h"
#endif
#include "native_scheduler.h"
#include "native_profile.h"
#include "parked_pause.h"
#include "Emu/emucap/emucap_rpcs3.h"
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
// Private concrete provider: production callers cannot inject a verifier,
// owner bool, renderer pointer alias, MTRSX assumption, or Core stamp.
struct ActualPausePlatform {
  using Reader=native_fxo_lifetime::Reader;
  using Renderer=::rsx::thread;
  bool reader(const Reader& r,uint64_t epoch)const {
    return r.nonempty_verified()&&r.valid()&&r.epoch()==epoch;
  }
  std::unique_ptr<Reader> owner_reader(std::string& error)const {
    auto value=std::make_unique<Reader>();
    if(!native_fxo_lifetime::try_read(*value,error))return {};
    return value;
  }
  template<class Origin>bool validate(const Origin& o,bool primary,std::string& error)const {
    auto* pause=emucap_rpcs3_pause_coordinator();
    const auto p=native_scheduler::checkpoint();
    native_profile::Receipt birth;
    if(!pause||pause!=o.pause||!o.generation||!pause->is_quiescent(o.generation)||
       ::rsx::get_current_renderer()!=o.renderer||!o.renderer||o.renderer->is_stopped()||
       !o.renderer->rsx_thread_running||Emu.IsStopped()||
       !native_profile::read(birth,error)||g_cfg.video.multithreaded_rsx||
       p.tick!=o.position.tick||p.actor!=o.position.actor||p.sequence!=o.position.sequence||
       (primary&&!native_scheduler::physical_owner(p.actor))) {
      error="actual parked RSX profile/pause/Core identity unavailable";return false;
    }
    // Read REAL Core fields under its own synchronization, with NO mailbox
    // lock held. Null read_actual_delegate() on a service thread is not proof.
    const auto words=native_scheduler::semantic_words();
    bool delegate=false,transaction=false,cancel=false;
    for(const auto& [key,value]:words) {
      if(key=="scheduler.device_delegate.phase"){if(value){error="actual Core delegate remains active";return false;}delegate=true;}
      if(key=="scheduler.transaction.actor"){if(value&&value!=p.actor){error="foreign Core transaction";return false;}transaction=true;}
      if(key=="scheduler.cancelled"){if(value){error="Core cancelled";return false;}cancel=true;}
    }
    if(!delegate||!transaction||!cancel){error="actual full Core pause projection missing";return false;}
    return pause==emucap_rpcs3_pause_coordinator()&&pause->is_quiescent(o.generation)&&
      ::rsx::get_current_renderer()==o.renderer;
  }
  bool mailbox_locked(Renderer* r,std::string& error)const {
    if(!observed||!booted||!parked||finished||cancelled||native_owner!=r||!native_thread||
       pending||active||cache_filling||!cache_defined||
       native_thread->emucap_peek_state()>=thread_state::aborting||native_thread->emucap_has_pending_tasks()) {
      error="actual RSX mailbox is not a complete parked owner";return false;
    }
    return true;
  }
  bool owner_actual(Renderer* r,std::string& error)const {
    if(native_owner!=r||owner_thread!=std::this_thread::get_id()||
       get_current_cpu_thread()!=r||thread_ctrl::get_current()!=native_thread||
       g_cfg.video.multithreaded_rsx) {
      error="pause entry is not the actual single RSX owner";return false;
    }
    return true;
  }
  unsigned holds(Renderer* r)const{return r->external_interrupt_lock.load();}
  bool ack(Renderer* r)const{return r->external_interrupt_ack.load();}
  bool take(Renderer* r)const {
    return r->external_interrupt_lock.fetch_op([](u32& value){if(value!=UINT32_MAX)++value;})!=UINT32_MAX;
  }
  bool drop(Renderer* r)const {
    return r->external_interrupt_lock.fetch_op([](u32& value){if(value)--value;})!=0;
  }
};
// Separate pre-GCM authority. This class is PRIVATE to the actual owner TU;
// no caller can provide a ready/booted boolean or a fabricated platform.
struct ActualBootstrapPlatform : ActualPausePlatform {
  template<class Origin>bool validate(const Origin& o,bool primary,std::string& error)const {
    auto* pause=emucap_rpcs3_pause_coordinator();
    const auto p=native_scheduler::checkpoint();
    native_profile::Receipt birth;
    if(!pause||pause!=o.pause||!o.generation||!pause->is_quiescent(o.generation)||
       !o.renderer||::rsx::get_current_renderer()!=o.renderer||o.renderer->is_stopped()||
       o.renderer->rsx_thread_running||Emu.IsStopped()||Emu.DeserialManager()||
       !native_profile::read(birth,error)||g_cfg.video.multithreaded_rsx||
       p.tick!=o.position.tick||p.actor!=o.position.actor||p.sequence!=o.position.sequence||
       (primary&&!native_scheduler::physical_owner(p.actor))) {
      error="actual bootstrap RSX profile/pause/Core/NoRestore identity unavailable";return false;
    }
    const auto words=native_scheduler::semantic_words();
    bool delegate=false,transaction=false,cancel=false;
    for(const auto& [key,value]:words) {
      if(key=="scheduler.device_delegate.phase"){if(value){error="bootstrap Core delegate remains active";return false;}delegate=true;}
      if(key=="scheduler.transaction.actor"){if(value&&value!=p.actor){error="foreign bootstrap Core transaction";return false;}transaction=true;}
      if(key=="scheduler.cancelled"){if(value){error="bootstrap Core cancelled";return false;}cancel=true;}
    }
    if(!delegate||!transaction||!cancel){error="actual bootstrap full Core projection missing";return false;}
    return pause==emucap_rpcs3_pause_coordinator()&&pause->is_quiescent(o.generation)&&
      ::rsx::get_current_renderer()==o.renderer&&!o.renderer->rsx_thread_running&&
      !Emu.DeserialManager();
  }
  bool mailbox_locked(Renderer* r,std::string& error)const {
    if(!observed||booted||!parked||finished||cancelled||native_owner!=r||!native_thread||
       pending||active||cache_filling||cache_defined||r->rsx_thread_running||r->ctrl||r->fifo_ctrl||
       native_thread->emucap_peek_state()>=thread_state::aborting||native_thread->emucap_has_pending_tasks()) {
      error="actual RSX mailbox is not the retained pre-GCM bootstrap owner";return false;
    }
    return true;
  }
};
ActualPausePlatform actual_pause_platform;
using ActualPauseGate=parked_pause::Gate<ActualPausePlatform>;
ActualPauseGate pause_route(actual_pause_platform,mutex);
ActualBootstrapPlatform actual_bootstrap_platform;
using ActualBootstrapGate=parked_pause::Gate<ActualBootstrapPlatform>;
ActualBootstrapGate bootstrap_pause_route(actual_bootstrap_platform,mutex);
// Called ONLY by the actual await_task/owner frame, with no mailbox lock.
// The owner-local physical Reader survives the complete Native wait_pause.
// Native wait_pause's sole FXO path is dma_manager::sync under MTRSX; the
// exact sealed profile and current branch are independently checked above.
bool service_parked_pause(::rsx::thread& owner) {
  // Both gates reserve the SAME native mailbox. No work can change stages
  // while either epoch/owner-local Reader is retained.
  if(bootstrap_pause_route.blocks_work()) {
    std::string error;auto frame=bootstrap_pause_route.enter_owner(owner,error);
    if(!frame){bootstrap_pause_route.revoke(error.c_str());return false;}
    owner.wait_pause();
    return frame->finish(error);
  }
  if(!pause_route.blocks_work()){owner.wait_pause();return true;}
  std::string error;auto frame=pause_route.enter_owner(owner,error);
  if(!frame){pause_route.revoke(error.c_str());return false;}
  owner.wait_pause();
  return frame->finish(error);
}
// Caller holds the mailbox mutex. A never-entered task may be cancelled; an
// actual started delegate MUST remain retained until that owner leaves it.
void close_unstarted(const char* reason) {
  finished=true;pause_route.revoke_locked(reason);bootstrap_pause_route.revoke_locked(reason);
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
    if(owner.external_interrupt_lock&&!service_parked_pause(owner))return {};
    std::shared_ptr<Task> work;
    {
      std::unique_lock lock(mutex);
      parked=true;
      if(owner.is_stopped()||(native_thread&&native_thread->emucap_peek_state()>=thread_state::aborting)) {
        close_unstarted("actual RSX owner stopped before entering queued turn");return {};
      }
      if(!pause_route.blocks_work_locked()&&!bootstrap_pause_route.blocks_work_locked()&&!cancelled&&pending) {work=pending;pending.reset();parked=false;work->started=true;}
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
struct PauseTicket::Impl {ActualPauseGate::Ticket ticket;};
struct ParkedPauseLease::Impl {
  // Own a genuine local lifetime in addition to the caller's retained cut.
  // Member order destroys the native hold/mailbox lease BEFORE this Reader.
  native_fxo_lifetime::Reader lifetime;
  ActualPauseGate::Lease lease;
};
ParkedPauseLease::ParkedPauseLease()=default;
ParkedPauseLease::~ParkedPauseLease()=default;
ParkedPauseLease::ParkedPauseLease(ParkedPauseLease&&)noexcept=default;
ParkedPauseLease& ParkedPauseLease::operator=(ParkedPauseLease&&)noexcept=default;
bool ParkedPauseLease::take_renderer_hold(std::string& e){return impl_&&impl_->lease.take_renderer_hold(e);}
bool ParkedPauseLease::await_ack(std::string& e){return impl_&&impl_->lease.await_ack(e);}
bool ParkedPauseLease::check(std::string& e){return impl_&&impl_->lease.check(e);}
bool ParkedPauseLease::unpause(std::string& e){return impl_&&impl_->lease.unpause(e);}
bool ParkedPauseLease::release(std::string& e){
  if(!impl_||!impl_->lease.release(e))return false;
  impl_.reset(); // same owner thread: native hold/authority BEFORE own Reader
  return true;
}
bool ParkedPauseLease::ticket(PauseTicket& out,std::string& e){
  if(!impl_){e="empty parked pause lease";return false;}
  auto value=std::make_shared<PauseTicket::Impl>();if(!impl_->lease.ticket(value->ticket,e))return false;
  out.impl_=std::move(value);return true;
}
bool try_prepare_parked_pause(const native_fxo_lifetime::Reader& reader,::rsx::thread& renderer,
    uint64_t gen,native_scheduler::Checkpoint p,ParkedPauseLease& out,std::string& e) {
  if(!enabled()||!reader.nonempty_verified()||!reader.valid()){e="parked pause requires actual local FXO lifetime";return false;}
  if(out.impl_){e="parked pause output already used";return false;}
  auto value=std::make_unique<ParkedPauseLease::Impl>();
  if(!native_fxo_lifetime::try_read(value->lifetime,e)||!reader.valid()||
     value->lifetime.epoch()!=reader.epoch()){e="actual parked pause lifetime origin changed";return false;}
  ActualPauseGate::Origin origin{&renderer,emucap_rpcs3_pause_coordinator(),gen,{p.tick,p.actor,p.sequence},reader.epoch()};
  if(!pause_route.prepare(value->lifetime,origin,value->lease,e)||!reader.valid())return false;
  out.impl_=std::move(value);return true;
}
bool try_join_parked_pause(const PauseTicket& ticket,const native_fxo_lifetime::Reader& reader,
    ParkedPauseLease& out,std::string& e) {
  if(!ticket.impl_||!reader.nonempty_verified()||!reader.valid()||out.impl_){e="invalid parked pause join/ticket/Reader";return false;}
  auto value=std::make_unique<ParkedPauseLease::Impl>();
  if(!native_fxo_lifetime::try_read(value->lifetime,e)||!reader.valid()||
     value->lifetime.epoch()!=reader.epoch()){e="actual secondary pause lifetime origin changed";return false;}
  if(!pause_route.join(ticket.impl_->ticket,value->lifetime,value->lease,e)||!reader.valid())return false;
  out.impl_=std::move(value);return true;
}
struct BootstrapPauseTicket::Impl {ActualBootstrapGate::Ticket ticket;};
struct BootstrapPauseLease::Impl {
  // The physical local Reader outlives the native hold/mailbox epoch.
  native_fxo_lifetime::Reader lifetime;
  ActualBootstrapGate::Lease lease;
};
BootstrapPauseLease::BootstrapPauseLease()=default;
BootstrapPauseLease::~BootstrapPauseLease()=default;
BootstrapPauseLease::BootstrapPauseLease(BootstrapPauseLease&&)noexcept=default;
BootstrapPauseLease& BootstrapPauseLease::operator=(BootstrapPauseLease&&)noexcept=default;
bool BootstrapPauseLease::take_renderer_hold(std::string& e){return impl_&&impl_->lease.take_renderer_hold(e);}
bool BootstrapPauseLease::await_ack(std::string& e){return impl_&&impl_->lease.await_ack(e);}
bool BootstrapPauseLease::check(std::string& e){return impl_&&impl_->lease.check(e);}
bool BootstrapPauseLease::unpause(std::string& e){return impl_&&impl_->lease.unpause(e);}
bool BootstrapPauseLease::release(std::string& e){
  if(!impl_||!impl_->lease.release(e))return false;
  impl_.reset();return true;
}
bool BootstrapPauseLease::ticket(BootstrapPauseTicket& out,std::string& e){
  if(!impl_){e="empty bootstrap pause lease";return false;}
  auto value=std::make_shared<BootstrapPauseTicket::Impl>();
  if(!impl_->lease.ticket(value->ticket,e))return false;
  out.impl_=std::move(value);return true;
}
bool try_prepare_bootstrap_pause(const native_fxo_lifetime::Reader& reader,::rsx::thread& renderer,
    uint64_t gen,native_scheduler::Checkpoint p,BootstrapPauseLease& out,std::string& e) {
  if(!enabled()||!reader.nonempty_verified()||!reader.valid()){e="bootstrap pause requires actual local FXO lifetime";return false;}
  if(out.impl_){e="bootstrap pause output already used";return false;}
  auto value=std::make_unique<BootstrapPauseLease::Impl>();
  if(!native_fxo_lifetime::try_read(value->lifetime,e)||!reader.valid()||
     value->lifetime.epoch()!=reader.epoch()){e="actual bootstrap lifetime origin changed";return false;}
  ActualBootstrapGate::Origin origin{&renderer,emucap_rpcs3_pause_coordinator(),gen,{p.tick,p.actor,p.sequence},reader.epoch()};
  if(!bootstrap_pause_route.prepare(value->lifetime,origin,value->lease,e)||!reader.valid())return false;
  out.impl_=std::move(value);return true;
}
bool try_join_bootstrap_pause(const BootstrapPauseTicket& ticket,const native_fxo_lifetime::Reader& reader,
    BootstrapPauseLease& out,std::string& e) {
  if(!ticket.impl_||!reader.nonempty_verified()||!reader.valid()||out.impl_){e="invalid bootstrap pause join/ticket/Reader";return false;}
  auto value=std::make_unique<BootstrapPauseLease::Impl>();
  if(!native_fxo_lifetime::try_read(value->lifetime,e)||!reader.valid()||
     value->lifetime.epoch()!=reader.epoch()){e="actual secondary bootstrap lifetime origin changed";return false;}
  if(!bootstrap_pause_route.join(ticket.impl_->ticket,value->lifetime,value->lease,e)||!reader.valid())return false;
  out.impl_=std::move(value);return true;
}
bool bootstrap_pause_admission_blocked(){return bootstrap_pause_route.blocks_work();}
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
    if((observed&&native_owner!=&owner)||booted||owner.fifo_ctrl||owner.ctrl||cache_filling)return false;
    // BEFORE publication: Native FIFO construction has not happened yet.
    cache_defined=false;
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
    if(owner.external_interrupt_lock) (void)service_parked_pause(owner);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}
bool run_owner(::rsx::thread& owner,std::function<bool()> iteration) {
  if(!enabled())return false;
  {
    std::lock_guard lock(mutex);
    // Actual Native on_task has constructed this FIFO before calling us.
    // An incomplete cache cannot be made defined by a permission grant.
    if(!owner.fifo_ctrl||cache_filling)throw std::runtime_error("RSX bootstrap returned without complete Native FIFO construction");
    cache_defined=true;booted=true;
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
template<class NativeCpu> static bool prepare_source(NativeCpu& source,std::optional<uint64_t>& epoch,std::string& error) {
#ifdef EMUCAP_RPCS3_COLD_CONTROLLER
  if(cold_controller::admission_blocked()){error="RSX work excluded by cold controller";return false;}
#endif
  if(pause_route.blocks_work()||bootstrap_pause_route.blocks_work()){error="RSX work excluded by parked/bootstrap pause lease";return false;}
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
    if(pause_route.blocks_work_locked()||bootstrap_pause_route.blocks_work_locked()||cancelled||finished||owner->is_stopped()||pending||active){error="RSX source overlaps another turn or stopped owner";return false;}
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
template<class NativeCpu> static bool deliver_source(NativeCpu& source,uint64_t epoch,uint64_t deadline,
             const std::function<bool()>& enter,const std::function<bool()>& leave,std::string& error) {
#ifdef EMUCAP_RPCS3_COLD_CONTROLLER
  if(cold_controller::admission_blocked()){error="RSX work excluded by cold controller";return false;}
#endif
  if(pause_route.blocks_work()||bootstrap_pause_route.blocks_work()){error="RSX delivery excluded by parked/bootstrap pause lease";return false;}
  auto work=std::make_shared<Task>();work->epoch=epoch;work->source=source.id;work->deadline=deadline;
  work->enter=enter;work->leave=leave;
  lv2_obj::prepare_for_sleep(source);
  SafeWait wait;if(!wait)return false;
  {
    std::unique_lock lock(mutex);
    if(pause_route.blocks_work_locked()||bootstrap_pause_route.blocks_work_locked()||cancelled||finished||!native_owner||native_owner->is_stopped()||pending||active||epoch!=next_epoch) {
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
  std::lock_guard lock(mutex);cancelled=true;pause_route.revoke_locked("RSX cancellation");bootstrap_pause_route.revoke_locked("RSX cancellation");
  if(pending&&!pending->started){pending->done=true;pending->ok=false;pending.reset();}
  cv.notify_all();
}
bool prepare(ppu_thread& source,std::optional<uint64_t>& epoch,std::string& error) {return prepare_source(source,epoch,error);}
bool prepare(cpu_thread& source,std::optional<uint64_t>& epoch,std::string& error) {
 return native_cpu_source::valid(source,error)&&prepare_source(source,epoch,error);
}
bool deliver(ppu_thread& source,uint64_t epoch,uint64_t deadline,const std::function<bool()>& enter,const std::function<bool()>& leave,std::string& error) {
 return deliver_source(source,epoch,deadline,enter,leave,error);
}
bool deliver(cpu_thread& source,uint64_t epoch,uint64_t deadline,const std::function<bool()>& enter,const std::function<bool()>& leave,std::string& error) {
 return native_cpu_source::valid(source,error)&&deliver_source(source,epoch,deadline,enter,leave,error);
}

}
