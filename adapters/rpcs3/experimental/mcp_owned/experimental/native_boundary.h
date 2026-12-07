// Experimental controller operations executed by the scheduled native CPU.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "boundary_queue.h"
#include "mcp_transaction.h"
#include "native_fxo_lifetime.h"
#include "native_rsx_turn.h"
#include "cold_controller.h"
#include <functional>
// BEGIN SERVICE OWNER SLOT
#include <condition_variable>
#include <memory>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
namespace emucap_rpcs3::native_boundary {
// Shared state contains NO Native pointer, Reader or thread-bound resource.
// Only the actual Common service-entry hook calls service_enter(). Its TLS
// owner releases Native resources on that service's exit, then publishes drain.
template<class Resource> class ServiceOwnerSlot {
  struct State {
    std::mutex mutex;
    std::condition_variable changed;
    bool entered=false,closed=false,drained=false;
    std::thread::id owner;
  };
  struct Owner {
    std::shared_ptr<State> state;
    emucap_producer::InputTarget target;
    std::unique_ptr<Resource> resource;
    size_t reads=0;
    bool registered=false;
    explicit Owner(std::shared_ptr<State> s):state(std::move(s)){}
    ~Owner(){
      if(!registered)return;
      if(state->owner!=std::this_thread::get_id()||reads)std::terminate();
      {std::lock_guard lock(state->mutex);state->closed=true;}
      resource.reset(); // Actual Native unpause/cap release/Reader, NO slot lock.
      {std::lock_guard lock(state->mutex);state->drained=true;}
      state->changed.notify_all();
    }
  };
  static auto& owners(){static thread_local std::vector<std::unique_ptr<Owner>> local;return local;}
  std::shared_ptr<State> state_=std::make_shared<State>();
  Owner* local()const{
    for(auto& o:owners())if(o->state==state_)return o.get();
    return nullptr;
  }
  static bool same_target(emucap_producer::InputTarget a,emucap_producer::InputTarget b){
    return a.storage==b.storage&&a.producer==b.producer&&a.backend==b.backend&&a.session==b.session;
  }
public:
  class RuntimeRead {
    Owner* owner_=nullptr;
    friend class ServiceOwnerSlot;
    explicit RuntimeRead(Owner* o):owner_(o){++owner_->reads;}
    void reset(){if(owner_){if(owner_->state->owner!=std::this_thread::get_id()||!owner_->reads)std::terminate();--owner_->reads;owner_=nullptr;}}
  public:
    RuntimeRead()=default;
    ~RuntimeRead(){reset();}
    RuntimeRead(const RuntimeRead&)=delete;
    RuntimeRead& operator=(const RuntimeRead&)=delete;
    RuntimeRead(RuntimeRead&& o)noexcept:owner_(o.owner_){o.owner_=nullptr;}
    RuntimeRead& operator=(RuntimeRead&& o)noexcept{if(this!=&o){reset();owner_=o.owner_;o.owner_=nullptr;}return *this;}
    Resource* get()const{
      if(!owner_||owner_->state->owner!=std::this_thread::get_id())return nullptr;
      std::lock_guard lock(owner_->state->mutex);
      return owner_->state->closed?nullptr:owner_->resource.get();
    }
    // A revoke removes authority, not physical storage. An already borrowed
    // frame must still be able to perform its direct actual check/cleanup.
    Resource* operator->()const{
      return owner_&&owner_->state->owner==std::this_thread::get_id()?owner_->resource.get():nullptr;
    }
    explicit operator bool()const{return get()!=nullptr;}
    RuntimeRead borrow()const{
      if(!get()||owner_->reads==std::numeric_limits<size_t>::max())return {};
      return RuntimeRead(owner_);
    }
  };
  ServiceOwnerSlot()=default;
  ServiceOwnerSlot(const ServiceOwnerSlot&)=delete;
  ServiceOwnerSlot& operator=(const ServiceOwnerSlot&)=delete;
  bool service_enter(std::string& error){
    if(auto* o=local()){
      std::lock_guard lock(state_->mutex);
      if(!state_->closed&&o->registered)return true;
      error="service owner was revoked";return false;
    }
    auto candidate=std::make_unique<Owner>(state_);
    std::lock_guard lock(state_->mutex);
    if(state_->closed||state_->entered){error="closed/foreign service entry";return false;}
    // Allocation can throw BEFORE enrollment; no false drain wait is left.
    owners().push_back(std::move(candidate));
    state_->owner=std::this_thread::get_id();state_->entered=true;
    owners().back()->registered=true;return true;
  }
  bool claimTarget(emucap_producer::InputTarget target,std::string& error){
    auto* o=local();
    std::lock_guard lock(state_->mutex);
    if(!o||state_->closed||!target.storage||!target.producer||!target.backend||!target.session||
       (o->target.storage&&!same_target(o->target,target))){error="closed/foreign service target";return false;}
    o->target=target;return true;
  }
  bool install(std::unique_ptr<Resource> resource,std::string& error){
    auto* o=local();
    {std::lock_guard lock(state_->mutex);
      if(!o||state_->closed||!o->target.storage||o->resource||!resource){error="controller install rejected";return false;}
      o->resource=std::move(resource);
    }
    return true; // Rejected resource argument dies OUTSIDE the lock, on owner.
  }
  RuntimeRead runtimeRead(emucap_producer::InputTarget target)const{
    auto* o=local();std::lock_guard lock(state_->mutex);
    if(!o||state_->closed||!same_target(o->target,target)||!o->resource||
       o->reads==std::numeric_limits<size_t>::max())return {};
    return RuntimeRead(o);
  }
  bool release(std::string& error){
    auto* o=local();
    {std::lock_guard lock(state_->mutex);
      if(!o){if(state_->drained||!state_->entered)return true;error="foreign controller release";return false;}
      if(o->reads){error="controller read still active";return false;}
    }
    o->resource.reset();return true; // Owner only; never under slot mutex.
  }
  void revoke(){
    {std::lock_guard lock(state_->mutex);state_->closed=true;}
    state_->changed.notify_all(); // Metadata detach ONLY; native storage stays on owner.
  }
  bool await_drained(std::string& error){
    std::unique_lock lock(state_->mutex);
    if(!state_->closed){error="drain requires prior revocation/wakeup";return false;}
    if(state_->entered&&!state_->drained&&state_->owner==std::this_thread::get_id()){
      error="service cannot join/drain itself";return false;
    }
    state_->changed.wait(lock,[&]{return !state_->entered||state_->drained;});return true;
  }
};
}
// END SERVICE OWNER SLOT
class ppu_thread;
class cpu_thread;
namespace rsx { class thread; }
namespace emucap_rpcs3::native_boundary {
struct Transfer;
struct Acceptance;
// UNIQUE owner-thread resource. Shared transfer receipts never own this object.
class ControllerHold {
public:
  static std::unique_ptr<ControllerHold> acquire(BoundaryQueue::Position,uint64_t,
      emucap_producer::InputTarget,bool (*cancelled)(),std::string&);
  ~ControllerHold();
  ControllerHold(const ControllerHold&)=delete;
  ControllerHold& operator=(const ControllerHold&)=delete;
  bool valid() const;
  bool acknowledge_retained(std::string&);
  ::rsx::thread* renderer() const {return valid()?renderer_:nullptr;}
private:
  friend struct Frozen;
  ControllerHold()=default;
  native_fxo_lifetime::Reader lifetime_;
  const void* coordinator_=nullptr;
  std::thread::id owner_;
  BoundaryQueue::Position position_;
  uint64_t generation_=0;
  ::rsx::thread* renderer_=nullptr;
  emucap_producer::InputTarget target_;
  bool held_=false,enrolled_=false;
  enum class Role {legacy,running,bootstrap,cold};
  Role role_=Role::legacy;
  mutable native_rsx_turn::ParkedPauseLease running_;
  mutable native_rsx_turn::BootstrapPauseLease bootstrap_;
  mutable cold_controller::ColdControllerLease cold_;
  std::shared_ptr<Acceptance> acceptance_;
  bool (*cancelled_)()=nullptr;
};
using ControllerSlot=ServiceOwnerSlot<ControllerHold>;
using RuntimeRead=ControllerSlot::RuntimeRead;
struct Frozen {
  struct OwnerFrame {};
  Frozen(BoundaryQueue::Position,uint64_t,OwnerFrame);
  Frozen(const RuntimeRead&,emucap_producer::InputTarget);
  // Legacy caller only: strict MCP requires the typed ControllerHold overload.
  Frozen(BoundaryQueue::Position, uint64_t, ::rsx::thread*);
  ~Frozen();
  Frozen(const Frozen&)=delete;
  Frozen& operator=(const Frozen&)=delete;
  BoundaryQueue::Position position;
  uint64_t generation;
  ::rsx::thread* renderer;
  bool retain_until_resume = false;
  bool valid() const;
  bool actual(std::string&) const;
  bool check(std::string&) const;
  mcp::Stamp stamp() const;
  bool retain(emucap_producer::InputTarget,std::string&);
  bool finish_handoff(std::string&);
private:
  void enroll();
  void acquire_renderer(::rsx::thread* expected,bool await_ack);
  native_fxo_lifetime::Reader lifetime_;
  // Independent local borrow pins the resource through this frame's destructor.
  RuntimeRead controller_read_;
  ControllerHold* controller_pin_=nullptr;
  mutable native_rsx_turn::ParkedPauseLease running_;
  mutable native_rsx_turn::BootstrapPauseLease bootstrap_;
  bool running_hold_=false,bootstrap_hold_=false;
  std::shared_ptr<Transfer> transfer_;
  const void* coordinator_=nullptr;
  std::thread::id owner_;
  BoundaryQueue::Position pinned_position_;
  uint64_t pinned_generation_=0;
  ::rsx::thread* pinned_renderer_=nullptr;
  bool own_renderer_hold_=false,enrolled_=false;
  std::string failure_;
};
using Action = std::function<bool(Frozen&, std::string&)>;
using Transaction = std::function<BoundaryQueue::Outcome(Frozen&, std::string&)>;
std::shared_ptr<BoundaryQueue::Ticket> enqueue(Action);
std::shared_ptr<BoundaryQueue::Ticket> enqueue_transaction(Transaction);
// Only call outside native locks, while the current PPU owns the logical core.
bool poll(ppu_thread&);
// Generic source is checked against real Native CPU kind and physical Core
// ownership; no SPU can borrow a fabricated PPU context.
bool poll(cpu_thread&);
bool poll_wait(cpu_thread&);
bool visit(cpu_thread&, Action, std::string& error);
bool visit_wait(cpu_thread&, Action, std::string& error);
// A committed HLE wait has already withdrawn native CPU/VM ownership. Resume
// its pending logical transaction without check_state() waiting on the very
// event that this transaction still has to deliver.
bool poll_wait(ppu_thread&);
bool visit(ppu_thread&, Action, std::string& error);
bool visit_wait(ppu_thread&, Action, std::string& error);
void retain(Frozen&);
bool retain(Frozen&,emucap_producer::InputTarget,std::string&);
bool retain_stop_and_drain(Frozen&,emucap_producer::InputTarget,std::string&);
bool retain_for_controller(emucap_producer::InputTarget,BoundaryQueue::Position&,std::string&);
bool retained();
// Short FXO Reader covers these accesses; released before the caller's CPU wait.
bool notify_cpus(std::string&);
void cancel();
}
