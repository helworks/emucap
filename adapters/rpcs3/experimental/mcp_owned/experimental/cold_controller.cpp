#include "stdafx.h"
#include "cold_controller.h"
#include "cold_state.h"
#include "cold_storage.h"
#include "cold_ack.h"
#include "parked_pause.h"
#include "native_profile.h"
#include "native_rsx_turn.h"
#include "Emu/emucap/emucap_rpcs3.h"
#include "Emu/IdManager.h"
#include "Emu/System.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/system_config.h"
#include "Utilities/Thread.h"
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
namespace emucap_rpcs3::cold_controller {
namespace {
using Reader=native_fxo_lifetime::Reader;
struct CreatedStorage {
  const void* container=nullptr;void* object=nullptr;::rsx::thread* renderer=nullptr;
  thread_base* host=nullptr;const void* descriptor=nullptr;
  void(*destroy)(void*)noexcept=nullptr;
  uint64_t pinned_epoch=0;
};
std::mutex mailbox;std::condition_variable changed;
CreatedStorage storage;
cold_state::Birth birth(::g_fxo);
thread_local ColdCreatorFrame::Impl* active_creator=nullptr;
[[noreturn]]void reject(const std::string& why){throw std::runtime_error("cold controller unsupported: "+why);}
void require(bool value,const std::string& why){if(!value)reject(why);}

// The creator supplies exact entry+destructor identity. The pin OWNS a real
// FXO lifecycle Reader: pointer equality alone never authorizes a lookup/read.
struct StoragePin {
  Reader lifetime;cold_state::Birth::Identity identity;
  bool acquire(std::string& error) {
    auto expected=birth.snapshot();if(!expected){error="cold creator/second drain/owner incomplete; no Reader attempted";return false;}
    if(!native_fxo_lifetime::try_read(lifetime,error))return false;
    identity=*expected;return actual(error);
  }
  bool actual(std::string& error)const {
    if(!lifetime.nonempty_verified()||!lifetime.valid()||!birth.check(identity,error))return false;
    CreatedStorage expected;
    {std::lock_guard lock(mailbox);expected=storage;}
    if(expected.container!=::g_fxo||!expected.object||!expected.descriptor||!expected.destroy||
       identity.container!=::g_fxo||identity.renderer!=expected.renderer){error="creator storage provider absent/foreign";return false;}
    const cold_storage::Identity binding{::g_fxo,expected.object,expected.descriptor,expected.destroy,lifetime.epoch()};
    if(!cold_storage::verify_entry(*::g_fxo,lifetime,binding,error)||
       ::rsx::get_current_renderer()!=expected.renderer||!lifetime.valid()||!birth.check(identity,error)) {
      error="actual creator-backed renderer storage unavailable";return false;
    }
    {std::lock_guard lock(mailbox);
     if(!storage.pinned_epoch)storage.pinned_epoch=lifetime.epoch();
     if(storage.pinned_epoch!=lifetime.epoch()){error="cold FXO instance epoch changed";return false;}}
    return true;
  }
};
struct ActualColdPlatform {
  using Reader=native_fxo_lifetime::Reader;using Renderer=::rsx::thread;
  bool reader(const Reader& value,uint64_t epoch)const{return value.nonempty_verified()&&value.valid()&&value.epoch()==epoch;}
  std::unique_ptr<Reader> owner_reader(std::string& error)const {
    // Called only after creator completion; no Reader survives creation or
    // either postponed callback drain. The owner pin retains actual storage.
    StoragePin pin;if(!pin.acquire(error))return {};
    return std::make_unique<Reader>(std::move(pin.lifetime));
  }
  template<class Origin>bool validate(const Origin& o,bool,std::string& error)const {
    const auto identity=birth.snapshot();if(!identity){error="actual cold owner phase unavailable";return false;}
    auto* coordinator=emucap_rpcs3_pause_coordinator();native_profile::Receipt profile;
    const auto p=native_scheduler::checkpoint();
    if(!Emu.IsReady()||Emu.DeserialManager()||!native_profile::read(profile,error)||
       !coordinator||coordinator!=o.pause||!o.generation||!coordinator->is_quiescent(o.generation)||
       p.tick!=o.position.tick||p.actor!=o.position.actor||p.sequence!=o.position.sequence||
       ::rsx::get_current_renderer()!=o.renderer||identity->renderer!=o.renderer) {
      error="actual cold Ready/profile/coordinator/position changed";return false;
    }
    // Read real Core startup state; do not assume actor/tick/sequence are zero
    // or impersonate a PPU on the first service thread.
    bool startup=false,delegate=false;
    for(const auto& [key,value]:native_scheduler::semantic_words()) {
      if(key=="scheduler.started"){if(value){error="Core already started; not a cold grant";return false;}startup=true;}
      if(key=="scheduler.device_delegate.phase"){if(value){error="Core delegate active at cold Ready";return false;}delegate=true;}
    }
    if(!startup||!delegate||!birth.check(*identity,error)){error="actual Core cold state missing/revoked";return false;}
    return coordinator==emucap_rpcs3_pause_coordinator()&&coordinator->is_quiescent(o.generation)&&Emu.IsReady();
  }
  bool mailbox_locked(Renderer* owner,std::string& error)const {
    if(!storage.host||storage.renderer!=owner||!birth.ready(error)||
       storage.host->emucap_peek_state()>=thread_state::aborting||storage.host->emucap_has_pending_tasks()||
       owner->is_stopped()||owner->is_initialized) {
      error="actual pre-on_task owner/storage/queue phase unavailable";return false;
    }
    return true;
  }
  bool owner_actual(Renderer* owner,std::string& error)const {
    const auto id=birth.snapshot();
    if(!id||id->owner!=std::this_thread::get_id()||get_current_cpu_thread()!=owner||
       thread_ctrl::get_current()!=storage.host||id->renderer!=owner) {
      error="cold ACK was not requested by actual registered RSX owner";return false;
    }
    return true;
  }
  unsigned holds(Renderer* r)const{return r->external_interrupt_lock.load();}
  bool ack(Renderer* r)const{return r->external_interrupt_ack.load();}
  bool take(Renderer* r)const{return r->external_interrupt_lock.fetch_op([](u32& v){if(v!=UINT32_MAX)++v;})!=UINT32_MAX;}
  bool drop(Renderer* r)const{return r->external_interrupt_lock.fetch_op([](u32& v){if(v)--v;})!=0;}
};
ActualColdPlatform platform;
using ControllerGate=parked_pause::Gate<ActualColdPlatform>;
ControllerGate controller(platform,mailbox);
}
bool enabled(){
  static const bool selected=[] {const char* v=std::getenv("EMUCAP_RPCS3_COLD_CONTROLLER");return v&&std::strcmp(v,"development-ready-v1")==0;}();
  return selected&&native_rsx_turn::enabled()&&native_fxo_lifetime::enabled()&&native_profile::requested();
}
struct ColdCreatorFrame::Impl {
  std::optional<cold_state::Birth::Creator> creator;
  const std::thread::id owner=std::this_thread::get_id();
};
ColdCreatorFrame::ColdCreatorFrame(utils::serial* ar){
  if(!enabled())return;
  require(!active_creator,"nested actual cold creator");
  native_profile::Receipt profile;std::string error;
  require(!ar&&!Emu.DeserialManager()&&Emu.IsReady()&&native_profile::read(profile,error),"cold creator has no fresh sealed Ready origin");
  impl_=std::make_unique<Impl>();auto creator=birth.begin(false,error);require(bool(creator),error);
  impl_->creator.emplace(std::move(*creator));active_creator=impl_.get();
}
ColdCreatorFrame::~ColdCreatorFrame(){if(impl_){if(impl_->owner!=std::this_thread::get_id())std::terminate();active_creator=nullptr;}}
void ColdCreatorFrame::first_drain(){if(impl_){std::string e;require(impl_->creator->first_drain(e),e);}}
void ColdCreatorFrame::second_drain(){if(impl_){std::string e;require(impl_->creator->second_drain(e),e);}}
void ColdCreatorFrame::complete(){if(impl_){std::string e;require(impl_->creator->complete(e),e);changed.notify_all();}}
namespace detail {
void before_renderer_create(utils::serial* ar){
  require(active_creator&&active_creator->owner==std::this_thread::get_id()&&!ar&&
      !Emu.DeserialManager()&&stx::g_launch_retainer.load()==1,"renderer creator is outside actual retained fresh System frame");
}
void renderer_created(void* object,::rsx::thread& renderer,thread_base* host){
  before_renderer_create(nullptr);require(object&&host,"actual renderer initializer returned no storage/host frame");
  CreatedStorage created;created.container=::g_fxo;created.object=object;created.renderer=&renderer;created.host=host;
  // This is the actual Native creator's writer frame, before launch release,
  // not a snapshot lookup pretending to own a Reader during initialization.
  unsigned count=0;
  for(const auto [info,entry]:*::g_fxo)if(entry==object){created.descriptor=&info;created.destroy=info.destroy;++count;}
  require(count==1&&created.descriptor&&created.destroy,"actual created renderer descriptor/destructor missing");
  std::string error;require(active_creator->creator->created(&renderer,error),error);
  {std::lock_guard lock(mailbox);storage=created;}
  changed.notify_all();
}
}
bool owner_wait_ready(::rsx::thread& owner){
  if(!enabled())return true;
  // Actual native entry after named_thread initialized its host context. The
  // creator recorded this exact host handle before releasing launch_retainer.
  {std::lock_guard lock(mailbox);
   require(storage.renderer==&owner&&storage.host==thread_ctrl::get_current()&&
       get_current_cpu_thread()==&owner,"foreign actual cold owner entry");}
  std::string error;auto actual_owner=birth.owner_enter(&owner,error);require(bool(actual_owner),error);
  for(;;){
    if(owner.is_stopped()||storage.host->emucap_peek_state()>=thread_state::aborting){controller.revoke("actual cold owner stopped");return false;}
    if(owner.external_interrupt_lock) {
      // A physical Reader is acquired here ONLY after the second drain and
      // the actual creator frame finished; never across creator callbacks.
      auto entry=controller.enter_owner(owner,error);
      if(!entry){controller.revoke(error.c_str());return false;}
      detail::pure_ack(owner,[&]{return storage.host->emucap_peek_state()>=thread_state::aborting;});
      if(!entry->finish(error)){controller.revoke(error.c_str());return false;}
    }
    if(!Emu.IsReady()&&!controller.blocks_work())return true;
    // Pure host notification/progress poll, not Native tasks or a Guest clock.
    std::unique_lock lock(mailbox);changed.wait_for(lock,std::chrono::milliseconds(1));
  }
}
bool admission_blocked(){return enabled()&&controller.blocks_work();}
struct ColdPauseTicket::Impl {ControllerGate::Ticket value;};
struct ColdControllerLease::Impl {StoragePin storage;ControllerGate::Lease value;};
ColdControllerLease::ColdControllerLease()=default;ColdControllerLease::~ColdControllerLease()=default;
ColdControllerLease::ColdControllerLease(ColdControllerLease&&)noexcept=default;
ColdControllerLease& ColdControllerLease::operator=(ColdControllerLease&&)noexcept=default;
bool ColdControllerLease::take_renderer_hold(std::string& e){return impl_&&impl_->storage.actual(e)&&impl_->value.take_renderer_hold(e);}
bool ColdControllerLease::await_ack(std::string& e){return impl_&&impl_->value.await_ack(e)&&impl_->storage.actual(e);}
bool ColdControllerLease::check(std::string& e){return impl_&&impl_->storage.actual(e)&&impl_->value.check(e)&&impl_->storage.actual(e);}
bool ColdControllerLease::unpause(std::string& e){return impl_&&impl_->value.unpause(e);}
bool ColdControllerLease::release(std::string& e){if(!impl_||!impl_->value.release(e))return false;impl_.reset();return true;}
bool ColdControllerLease::ticket(ColdPauseTicket& out,std::string& e){
  if(!check(e))return false;auto ticket=std::make_shared<ColdPauseTicket::Impl>();
  if(!impl_->value.ticket(ticket->value,e)||!check(e))return false;out.impl_=std::move(ticket);return true;
}
bool try_prepare_cold_pause(const Reader& caller,uint64_t generation,native_scheduler::Checkpoint p,ColdControllerLease& out,std::string& e){
  if(!enabled()||!caller.nonempty_verified()||!caller.valid()||out.impl_){e="actual cold caller lifetime/selection unavailable";return false;}
  auto local=std::make_unique<ColdControllerLease::Impl>();if(!local->storage.acquire(e)||!caller.valid())return false;
  auto* owner=::rsx::get_current_renderer();
  ControllerGate::Origin origin{owner,emucap_rpcs3_pause_coordinator(),generation,{p.tick,p.actor,p.sequence},local->storage.lifetime.epoch()};
  if(caller.epoch()!=origin.fxo_epoch||!controller.prepare(local->storage.lifetime,origin,local->value,e)||!caller.valid())return false;
  out.impl_=std::move(local);return true;
}
bool try_join_cold_pause(const ColdPauseTicket& ticket,const Reader& caller,ColdControllerLease& out,std::string& e){
  if(!enabled()||!ticket.impl_||!caller.nonempty_verified()||!caller.valid()||out.impl_){e="actual cold service ticket/lifetime unavailable";return false;}
  auto local=std::make_unique<ColdControllerLease::Impl>();if(!local->storage.acquire(e)||!caller.valid())return false;
  if(caller.epoch()!=local->storage.lifetime.epoch()||!controller.join(ticket.impl_->value,local->storage.lifetime,local->value,e)||!caller.valid())return false;
  out.impl_=std::move(local);return true;
}
void cancel(){controller.revoke("cold controller cancelled");changed.notify_all();}
}
