// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_boundary.h"
#include "native_scheduler.h"
#include "native_mcp_input.h"
#include "native_rsx_turn.h"
#include "Emu/emucap/emucap_rpcs3.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/Cell/lv2/sys_sync.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/IdManager.h"
#include "Emu/System.h"
#include "Emu/system_config.h"
#include "Utilities/Thread.h"
#include <atomic>
#include <cstdio>
#include <chrono>
#include <stdexcept>

namespace emucap_rpcs3::native_boundary {
struct Acceptance {}; // Metadata-only; safe on any thread.
struct Transfer {
  std::mutex mutex;
  std::condition_variable changed;
  const void* coordinator=nullptr;
  uint64_t generation=0,epoch=0;
  BoundaryQueue::Position position;
  ::rsx::thread* renderer=nullptr;
  emucap_producer::InputTarget target;
  native_rsx_turn::PauseTicket ticket;
  native_rsx_turn::BootstrapPauseTicket bootstrap_ticket;
  bool bootstrap=false;
  std::weak_ptr<Acceptance> accepted;
  bool published=false;
};
namespace {
BoundaryQueue requests;
thread_local Frozen* current = nullptr;
std::mutex transfer_mutex;
std::weak_ptr<Transfer> pending_transfer;
bool enroll_lifetime(native_fxo_lifetime::Reader& reader,bool& enrolled,std::string& error) {
  enrolled=native_fxo_lifetime::enabled();
  if(native_mcp_input::requested()&&!enrolled){error="MCP boundary requires actual FXO lifetime";return false;}
  return !enrolled||native_fxo_lifetime::try_read(reader,error);
}
bool ack_route(std::string& error) {
  if(!native_mcp_input::requested())return true;
  // Actual packet-v1's parked owner services wait_pause before taking work.
  // With MTRSX, wait_pause calls dma_manager::sync: no such route is admitted.
  if(!native_rsx_turn::enabled()||g_cfg.video.multithreaded_rsx) {
    error="MCP renderer ACK requires installed packet-v1 single-owner route";return false;
  }
  return true;
}
bool take_renderer_hold(::rsx::thread& renderer,std::string& error) {
  const auto previous=renderer.external_interrupt_lock.fetch_op([](u32& value) {
    if(value!=UINT32_MAX)++value;
  });
  if(previous==UINT32_MAX){error="renderer hold counter overflow";return false;}
  return true;
}
bool wait_ack(::rsx::thread& renderer,const native_fxo_lifetime::Reader& reader,
              bool enrolled,PauseCoordinator& pause,uint64_t generation,
              bool (*cancelled)(),std::string& error) {
  if(native_mcp_input::requested()&&!renderer.external_interrupt_ack) {
    // enabled()+single-owner config is not an actual retained parked-owner
    // capability. Do not hold an FXO Reader while an UNKNOWN producer might
    // need a lifecycle mutation in order to reach its ACK.
    error="MCP renderer ACK wait needs an actual parked-owner capability; unsupported before wait";
    return false;
  }
  while(!renderer.external_interrupt_ack) {
    if((enrolled&&!reader.valid())||!pause.is_quiescent(generation)||renderer.is_stopped()||
       Emu.IsStopped()||(cancelled&&cancelled())) {
      error="actual renderer ACK/lifetime cancelled";return false;
    }
    // Pure host wakeup only: thread_ctrl::wait/state may execute Native tasks.
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return (!enrolled||reader.valid())&&pause.is_quiescent(generation)&&!renderer.is_stopped();
}
}
bool notify_cpus(std::string& error) {
  native_fxo_lifetime::Reader reader;bool enrolled=false;
  if(!enroll_lifetime(reader,enrolled,error))return false;
  auto wake = [](u32, cpu_thread& cpu) { cpu.notify(); };
  if (g_fxo->is_init<id_manager::id_map<named_thread<ppu_thread>>>()) idm::select<named_thread<ppu_thread>>(wake);
  if (g_fxo->is_init<id_manager::id_map<named_thread<spu_thread>>>()) idm::select<named_thread<spu_thread>>(wake);
  return !enrolled||reader.valid(); // reader releases BEFORE any CPU wait.
}
ControllerHold::~ControllerHold() {
  if(owner_!=std::this_thread::get_id())std::terminate();
  acceptance_.reset();
  std::string error;
  // All Native cleanup runs on service owner BEFORE its drain ACK; lifetime_
  // is declared before the leases and is released AFTER them, even on failure.
  if(held_) {
    if(role_==Role::running){if(!running_.unpause(error)||!running_.release(error))std::terminate();}
    else if(role_==Role::bootstrap){if(!bootstrap_.unpause(error)||!bootstrap_.release(error))std::terminate();}
    else if(role_==Role::cold){if(!cold_.unpause(error)||!cold_.release(error))std::terminate();}
    else renderer_->unpause();
  }
}
std::unique_ptr<ControllerHold> ControllerHold::acquire(BoundaryQueue::Position position,uint64_t generation,
    emucap_producer::InputTarget target,bool (*cancelled)(),std::string& error) {
  auto held=std::unique_ptr<ControllerHold>(new ControllerHold);
  held->owner_=std::this_thread::get_id();held->position_=position;
  held->generation_=generation;held->target_=target;held->cancelled_=cancelled;
  held->acceptance_=std::make_shared<Acceptance>();
  if(!enroll_lifetime(held->lifetime_,held->enrolled_,error))return {};
  auto* pause=emucap_rpcs3_pause_coordinator();held->coordinator_=pause;
  if(!pause||!generation||!pause->is_quiescent(generation)||!Emu.IsPausedOrReady()||
     (native_mcp_input::requested()&&(!target.storage||!target.producer||!target.backend||!target.session))||
     !ack_route(error)) {error="controller hold lacks actual paused owner/target/ACK route";return {};}
  // FIRST Native renderer access, AFTER the actual local FXO Reader.
  auto* renderer=::rsx::get_current_renderer();
  if(!renderer){error="controller renderer unavailable";return {};}
  held->renderer_=renderer;
  if(native_mcp_input::requested()) {
    if(Emu.IsReady()) {
      held->role_=Role::cold;
      // Initial Ready is a distinct creator/owner capability. This API rejects
      // if its real creator/owner has not enrolled. No wait under this Reader.
      if(!cold_controller::try_prepare_cold_pause(held->lifetime_,generation,
           {position.tick,position.actor,position.sequence},held->cold_,error)||
         !held->cold_.take_renderer_hold(error)||!held->cold_.await_ack(error))return {};
    } else {
      std::shared_ptr<Transfer> transfer;
      {std::lock_guard lock(transfer_mutex);transfer=pending_transfer.lock();}
      if(!transfer){std::fprintf(stderr,"[emucap-mcp-halt] missing running transfer ready=%d running=%d paused=%d generation=%llu\n",Emu.IsReady(),Emu.IsRunning(),Emu.IsPaused(),static_cast<unsigned long long>(generation));error="running controller has no actual PPU handoff ticket";return {};}
      native_rsx_turn::PauseTicket ticket;
      native_rsx_turn::BootstrapPauseTicket bootstrap_ticket;
      bool bootstrap=false;
      {std::lock_guard lock(transfer->mutex);
        if(!transfer->published||transfer->coordinator!=pause||transfer->generation!=generation||
           transfer->epoch!=held->lifetime_.epoch()||transfer->renderer!=renderer||
           !mcp::same(transfer->position,position)||!mcp::same(transfer->target,target)){
          error="foreign/stale running controller handoff";return {};
        }
        bootstrap=transfer->bootstrap;
        if(bootstrap)bootstrap_ticket=transfer->bootstrap_ticket;
        else ticket=transfer->ticket;
      }
      if(bootstrap) {
        held->role_=Role::bootstrap;
        if(!native_rsx_turn::try_join_bootstrap_pause(bootstrap_ticket,held->lifetime_,held->bootstrap_,error)||
           !held->bootstrap_.take_renderer_hold(error)||!held->bootstrap_.await_ack(error))return {};
      } else {
        held->role_=Role::running;
        if(!native_rsx_turn::try_join_parked_pause(ticket,held->lifetime_,held->running_,error)||
           !held->running_.take_renderer_hold(error)||!held->running_.await_ack(error))return {};
      }
    }
  } else {
    if(!take_renderer_hold(*renderer,error))return {};
    held->held_=true;
    if(!wait_ack(*renderer,held->lifetime_,held->enrolled_,*pause,generation,cancelled,error))return {};
  }
  held->held_=true;
  if(!held->valid())return {};
  return held;
}
bool ControllerHold::valid() const {
  if(owner_!=std::this_thread::get_id()||!held_||(enrolled_&&!lifetime_.valid()))return false;
  std::string error;
  if(role_==Role::running&&!running_.check(error))return false;
  if(role_==Role::bootstrap&&!bootstrap_.check(error))return false;
  if(role_==Role::cold&&!cold_.check(error))return false;
  const bool cancelled=cancelled_&&cancelled_();
  if(cancelled||(enrolled_&&!lifetime_.valid()))return false; // POST the pure boot predicate.
  const auto* pause=emucap_rpcs3_pause_coordinator();const auto p=native_scheduler::checkpoint();
  return pause&&pause==coordinator_&&pause->is_quiescent(generation_)&&
    mcp::same(position_,{p.tick,p.actor,p.sequence})&&!Emu.IsStopped()&&
    ::rsx::get_current_renderer()==renderer_&&!!renderer_->external_interrupt_lock&&!!renderer_->external_interrupt_ack;
}
bool ControllerHold::acknowledge_retained(std::string& error) {
  if(!valid()){error="controller handoff has no current physical hold";return false;}
  std::shared_ptr<Transfer> transfer;
  {std::lock_guard lock(transfer_mutex);transfer=pending_transfer.lock();}
  if(!transfer)return true;
  std::lock_guard lock(transfer->mutex);
  if(!transfer->published||transfer->coordinator!=coordinator_||transfer->generation!=generation_||
     transfer->renderer!=renderer_||!mcp::same(transfer->position,position_)||
     (enrolled_&&transfer->epoch!=lifetime_.epoch())||
     (native_mcp_input::requested()&&!mcp::same(transfer->target,target_))) {
    error="controller handoff is stale/foreign to the retained owner cut";return false;
  }
  if(auto existing=transfer->accepted.lock();existing&&existing!=acceptance_){
    error="controller handoff already belongs to another physical hold";return false;
  }
  // Only an object made by acquire() can acknowledge; actual own hold/Reader
  // remain with the backend. No external count/boolean manufactures this pin.
  transfer->accepted=acceptance_;transfer->changed.notify_all();return true;
}
void Frozen::enroll() {
  owner_=std::this_thread::get_id();pinned_position_=position;pinned_generation_=generation;
  if(!enroll_lifetime(lifetime_,enrolled_,failure_))return;
  coordinator_=emucap_rpcs3_pause_coordinator();
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!pause||!generation||!pause->is_quiescent(generation)){failure_="boundary has no actual CPU pause ACK";return;}
}
void Frozen::acquire_renderer(::rsx::thread* expected,bool await_ack) {
  if(!failure_.empty())return;
  auto* pause=emucap_rpcs3_pause_coordinator();
  // enroll() already pins FXO storage. No renderer accessor/deref precedes it.
  auto* actual=::rsx::get_current_renderer();
  if(!actual||(expected&&actual!=expected)){failure_="boundary renderer identity unavailable/foreign";return;}
  if(auto* cpu=get_current_cpu_thread();cpu){
    if(cpu->id!=position.actor||(native_mcp_input::requested()&&!native_scheduler::physical_owner(cpu->id)))
      {failure_="boundary belongs to a different Native CPU owner";return;}
  }else if(!Emu.IsPausedOrReady()){failure_="foreign non-controller boundary thread";return;}
  if(await_ack&&!ack_route(failure_))return;
  if(!await_ack&&(!actual->external_interrupt_lock||!actual->external_interrupt_ack))
    {failure_="borrowed renderer has no existing actual hold ACK";return;}
  // Allocate the handoff control block before any transaction callback/effect.
  transfer_=std::make_shared<Transfer>();transfer_->coordinator=coordinator_;
  transfer_->generation=generation;transfer_->epoch=lifetime_.epoch();
  transfer_->position=position;transfer_->renderer=actual;
  renderer=actual;pinned_renderer_=actual;
  if(native_mcp_input::requested()&&await_ack) {
    if(!actual->rsx_thread_running) {
      // The distinct provider proves the actual parked bootstrap owner. This
      // observed field only selects a provider; it never grants authority.
      if(!native_rsx_turn::try_prepare_bootstrap_pause(lifetime_,*actual,generation,
           {position.tick,position.actor,position.sequence},bootstrap_,failure_)||
         !bootstrap_.take_renderer_hold(failure_)||!bootstrap_.await_ack(failure_)||
         !bootstrap_.ticket(transfer_->bootstrap_ticket,failure_))return;
      bootstrap_hold_=true;transfer_->bootstrap=true;
    } else {
      if(!native_rsx_turn::try_prepare_parked_pause(lifetime_,*actual,generation,
           {position.tick,position.actor,position.sequence},running_,failure_)||
         !running_.take_renderer_hold(failure_)||!running_.await_ack(failure_)||
         !running_.ticket(transfer_->ticket,failure_))return;
      running_hold_=true;
    }
  } else {
    if(!take_renderer_hold(*actual,failure_))return;
    own_renderer_hold_=true;
    if(await_ack&&!wait_ack(*actual,lifetime_,enrolled_,*pause,generation,nullptr,failure_))return;
  }
}
Frozen::Frozen(BoundaryQueue::Position p,uint64_t g,OwnerFrame):position(p),generation(g),renderer(nullptr) {
  enroll();acquire_renderer(nullptr,true);
}
Frozen::Frozen(BoundaryQueue::Position p,uint64_t g,::rsx::thread* expected):position(p),generation(g),renderer(nullptr) {
  enroll();
  if(native_mcp_input::requested()){failure_="MCP controller requires typed ControllerHold";return;}
  acquire_renderer(expected,false);
}
Frozen::Frozen(const RuntimeRead& read,emucap_producer::InputTarget target)
 :position(read?read->position_:BoundaryQueue::Position{}),generation(read?read->generation_:0),renderer(nullptr),
  controller_read_(read.borrow()) {
  enroll();
  auto* held=controller_read_.get();
  if(!held||!held->valid()||!mcp::same(target,held->target_)||
     (enrolled_&&held->lifetime_.epoch()!=lifetime_.epoch())){failure_="MCP controller cut/target revoked";return;}
  controller_pin_=held;renderer=held->renderer_;pinned_renderer_=renderer;
  // This frame's independent RuntimeRead prevents release through destruction.
  // No ad-hoc Native counter is acquired outside the typed parked/cold lease.
}
Frozen::~Frozen(){
  if(owner_!=std::this_thread::get_id())std::terminate();
  if(running_hold_){std::string error;if(!running_.unpause(error)||!running_.release(error))std::terminate();}
  if(bootstrap_hold_){std::string error;if(!bootstrap_.unpause(error)||!bootstrap_.release(error))std::terminate();}
  if(own_renderer_hold_)pinned_renderer_->unpause();
}
bool Frozen::valid() const {
  if(!failure_.empty()||owner_!=std::this_thread::get_id()||(!own_renderer_hold_&&!running_hold_&&!bootstrap_hold_&&!controller_pin_)||
     (enrolled_&&!lifetime_.valid())||generation!=pinned_generation_||renderer!=pinned_renderer_||
     !mcp::same(position,pinned_position_)||
     (controller_pin_&&(!controller_read_||!controller_pin_->valid())))return false;
  std::string error;if(running_hold_&&!running_.check(error))return false;
  if(bootstrap_hold_&&!bootstrap_.check(error))return false;
  const auto* pause = emucap_rpcs3_pause_coordinator();
  const auto actual=native_scheduler::checkpoint();
  return pause&&pause==coordinator_&&pause->is_quiescent(generation)&&renderer&&
    ::rsx::get_current_renderer()==renderer&&!!renderer->external_interrupt_lock&&
    !!renderer->external_interrupt_ack&&!Emu.IsStopped()&&
    mcp::same(position,{actual.tick,actual.actor,actual.sequence});
}
bool Frozen::actual(std::string& error)const{
  if(!valid()){error=failure_.empty()?"actual Native boundary owner/generation/hold revoked":failure_;return false;}
  return true;
}
bool Frozen::check(std::string& error)const{
  if(!actual(error))return false;
  bool accepted=true;
#if defined(__cpp_exceptions)
  try {
#endif
    if(native_mcp_input::requested())accepted=native_mcp_input::profile_current(error);
#if defined(__cpp_exceptions)
  }catch(...) {
    (void)actual(error);error="MCP current-profile verifier threw";return false;
  }
#endif
  const bool held=actual(error); // POST even false/throw, including FINAL.
  return accepted&&held;
}
mcp::Stamp Frozen::stamp()const{return {generation,position,coordinator_,renderer,this,owner_};}
bool Frozen::retain(emucap_producer::InputTarget target,std::string& error) {
  if(!actual(error)||!transfer_||controller_pin_||
     (native_mcp_input::requested()&&(!target.storage||!target.producer||!target.backend||!target.session))) {
    error="retained owner handoff lacks actual owner/target";return false;
  }
  std::lock_guard outer(transfer_mutex);
  if(auto existing=pending_transfer.lock();existing&&existing!=transfer_){error="another owner handoff is pending";return false;}
  std::lock_guard inner(transfer_->mutex);transfer_->target=target;
  transfer_->published=true;pending_transfer=transfer_;retain_until_resume=true;return true;
}
bool Frozen::finish_handoff(std::string& error) {
  if(!retain_until_resume||!transfer_)return true;
  std::unique_lock lock(transfer_->mutex);
  while(transfer_->accepted.expired()) {
    if(!valid()){error="retained owner handoff cancelled before backend ACK";return false;}
    transfer_->changed.wait_for(lock,std::chrono::milliseconds(1));
  }
  return valid(); // Caller then drops this whole frame BEFORE own_wait.finish.
}
bool retain(Frozen& boundary,emucap_producer::InputTarget target,std::string& error) {return boundary.retain(target,error);}
bool retain_stop_and_drain(Frozen& boundary,emucap_producer::InputTarget target,std::string& error) {
  if(!boundary.retain(target,error))return false;
  // Publication precedes the queue drain. A controller either queued while
  // holding transfer_mutex before this publication, or observes this exact
  // published cut. No check-then-enqueue can strand its ticket behind our wait.
  struct CurrentScope {
    Frozen* previous;
    explicit CurrentScope(Frozen& value):previous(current){current=&value;}
    ~CurrentScope(){current=previous;}
  } frame(boundary);
  if(!requests.execute(boundary.position,error))return false;
  return boundary.actual(error);
}
bool retain_for_controller(emucap_producer::InputTarget target,BoundaryQueue::Position& position,std::string& error) {
  if(!target.storage||!target.producer||!target.backend||!target.session){
    error="controller retain requires actual Producer target";return false;
  }
  std::shared_ptr<BoundaryQueue::Ticket> ticket;
  {
    std::lock_guard outer(transfer_mutex);
    if(auto transfer=pending_transfer.lock()) {
      std::lock_guard inner(transfer->mutex);
      if(transfer->published&&mcp::same(transfer->target,target)) {
        // Metadata wakeup only. ControllerHold still acquires and checks its
        // own Native Reader, typed ticket, physical ACK and complete origin.
        position=transfer->position;return true;
      }
    }
    ticket=enqueue([target](Frozen& boundary,std::string& why){
      return boundary.retain(target,why);
    });
  } // No metadata/MCP/Native lock spans this actual owner publication wait.
  return ticket->wait(position,error);
}
void retain(Frozen& boundary) {
  std::string error;
  if(!boundary.retain({},error))throw std::runtime_error(error);
}
bool retained() {
  std::shared_ptr<Transfer> transfer;
  {std::lock_guard lock(transfer_mutex);transfer=pending_transfer.lock();}
  if(!transfer)return false;
  const auto* pause = emucap_rpcs3_pause_coordinator();
  return pause&&pause==transfer->coordinator&&pause->is_quiescent(transfer->generation);
}
std::shared_ptr<BoundaryQueue::Ticket> enqueue(Action action) {
  if(!action)return requests.enqueue({});
  return enqueue_transaction([action=std::move(action)](Frozen& boundary,std::string& error){return BoundaryQueue::Outcome(action(boundary,error));});
}
std::shared_ptr<BoundaryQueue::Ticket> enqueue_transaction(Transaction action) {
  if(!action)return requests.enqueue({});
  return requests.enqueue([action = std::move(action)](auto position, std::string& error) {
    if (!current || !current->valid() || current->position.tick != position.tick ||
        current->position.actor != position.actor || current->position.sequence != position.sequence) {
      error = "RPC controller has no matching frozen logical boundary"; return BoundaryQueue::Outcome(false);
    }
    return action(*current, error);
  });
}
template<class NativeCpu> static bool poll_impl(NativeCpu& ppu, bool blocked) {
  if (!requests.has_pending()) return true;
  std::string error;
  Action work=[](Frozen& boundary, std::string& failure) {
    current = &boundary;
    const bool executed = requests.execute(boundary.position, failure);
    current = nullptr;
    return executed;
  };
  const bool ok=blocked?visit_wait(ppu,work,error):visit(ppu,work,error);
  if (!ok) requests.cancel();
  return ok;
}
bool poll(ppu_thread& ppu) { return poll_impl(ppu, false); }
bool poll_wait(ppu_thread& ppu) { return poll_impl(ppu, true); }
bool poll(cpu_thread& source) {return poll_impl(source,false);}
bool poll_wait(cpu_thread& source) {return poll_impl(source,true);}
template<class NativeCpu> static bool visit_impl(NativeCpu& ppu, Action action, std::string& error, bool reacquire) {
  auto* pause = emucap_rpcs3_pause_coordinator();
  if (!pause) { error = "RPC frozen controller is unavailable"; return false; }
  const auto position = native_scheduler::checkpoint();
  if (position.actor != ppu.id) { error = "RPC controller does not own the logical actor"; return false; }
  // Withdraw reservation/passive VM ownership before waiting for other CPUs.
  // The current CPU now acts as the controller, retaining the core token; no
  // native/IDM/core lock is held while excluding auxiliary and renderer writers.
  lv2_obj::prepare_for_sleep(ppu);
  const uint64_t generation = pause->request_pause();
  SafeWait own_wait;
  if (!generation || !own_wait) {
    if (generation) pause->resume(generation);
    error = "RPC controller cannot acknowledge its own boundary"; return false;
  }
  bool retain = false;
  bool ok=false;
#if defined(__cpp_exceptions)
  try {
#endif
  ok = notify_cpus(error); // Its short FXO Reader is released here.
  if(ok)ok=pause->wait_until_quiescent(generation); // NO FXO/MCP/IDM/Pad lease.
  if (ok) {
    // This frame acquires FXO before its first renderer accessor. The frame
    // owns both storage and its hold until the last Native unpause below.
    Frozen boundary{{position.tick,position.actor,position.sequence},generation,Frozen::OwnerFrame{}};
    ok = boundary.actual(error);
    if (ok) {
      try { ok = action(boundary, error); }
      catch (const std::exception& e) { error = e.what(); ok = false; }
      catch (...) { error = "RPC frozen controller callback threw"; ok = false; }
      retain = boundary.retain_until_resume;
      if(retain&&!boundary.finish_handoff(error))ok=false;
    }
  } // Renderer unpause AND FXO Reader release, before either CPU wait below.
#if defined(__cpp_exceptions)
  }catch(const std::exception& exception) {
    error=exception.what();ok=false;retain=false;
  }catch(...) {
    error="Native boundary preparation threw";ok=false;retain=false;
  }
#endif
  if (retain) {
    // The backend acknowledged a matching independent typed hold, or actual
    // cancel revoked the cut. This owner carries NO storage/gate into resume.
    const bool permitted = own_wait.finish();
    return ok && permitted && (!reacquire || !ppu.check_state());
  }
  const bool resumed = pause->resume(generation);
  if (!own_wait.finish()) return false;
  if ((!ok || !resumed) && error.empty()) error = "RPC frozen controller cancelled";
  return ok && resumed && (!reacquire || !ppu.check_state());
}
bool visit(ppu_thread& ppu, Action action, std::string& error) { return visit_impl(ppu, std::move(action), error, true); }
bool visit_wait(ppu_thread& ppu, Action action, std::string& error) { return visit_impl(ppu, std::move(action), error, false); }
static bool supported_source(cpu_thread& source,std::string& error) {
  const auto kind=source.get_class();
  if(kind!=thread_class::ppu && kind!=thread_class::spu) {
    error="RPC generic controller requires actual PPU/SPU Native CPU source";return false;
  }
  if(!native_scheduler::physical_owner(source.id)) {
    error="RPC generic controller source does not physically own its causal token";return false;
  }
  return true;
}
bool visit(cpu_thread& source,Action action,std::string& error) {
  return supported_source(source,error)&&visit_impl(source,std::move(action),error,true);
}
bool visit_wait(cpu_thread& source,Action action,std::string& error) {
  return supported_source(source,error)&&visit_impl(source,std::move(action),error,false);
}
void cancel() {
  requests.cancel();native_rsx_turn::cancel();cold_controller::cancel();
  std::shared_ptr<Transfer> transfer;
  {std::lock_guard lock(transfer_mutex);transfer=pending_transfer.lock();}
  if(transfer)transfer->changed.notify_all();
}
}
