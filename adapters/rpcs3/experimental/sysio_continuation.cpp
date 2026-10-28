// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "sysio_continuation.h"
#include "native_scheduler.h"
#include "native_rsx_turn.h"
#include "native_lifecycle.h"
#include "native_profile.h"
#include "emucap_rpcs3_observation_guard.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/lv2/sys_sync.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/System.h"
#include "Input/pad_thread.h"
#include <cstdlib>
#include <cstring>
#include <shared_mutex>
#include <map>
#include <stdexcept>
#include <thread>
extern bool cellPad_NotifyStateChange(usz,u64,bool,bool);
namespace emucap_rpcs3::sysio_native {
namespace s=sysio_continuation;
namespace {
s::Ledger& ledger(){static auto* value=new s::Ledger;return *value;}
[[noreturn]] void reject(const std::string& why){throw std::runtime_error("unsupported sys_io continuation: "+why);}
s::Owner position(){const auto p=native_scheduler::checkpoint();return {p.tick,p.actor,p.sequence};}

// This actual Native actor capability has NO public constructor/provider.
// Native TLS alone is not authority: current CPU, actual IDM object, physical
// Core ownership (including its real host thread) and FXO lease must all agree.
class NativeQueueSourceActor {
  native_fxo_lifetime::Reader fxo_;
  std::shared_lock<::shared_mutex> idm_;
  ppu_thread* source_=nullptr;
  const std::thread::id owner_=std::this_thread::get_id();
public:
  NativeQueueSourceActor():idm_(id_manager::g_mutex,std::defer_lock){
    source_=cpu_thread::get_current<ppu_thread>();
    if(!source_||!native_scheduler::physical_owner(source_->id))reject("sender has no actual NativeQueueSourceActor Core owner");
    std::string error;if(!native_fxo_lifetime::try_read(fxo_,error))reject(error);
    if(Emu.DeserialManager())reject("native deserialization cannot enroll sys_io continuations");
    if(!idm_.try_lock())reject("Native queue source IDM cut busy; no wait under Native locks");
    verify();
  }
  void verify()const {
    if(owner_!=std::this_thread::get_id()||cpu_thread::get_current<ppu_thread>()!=source_||
       !fxo_.valid()||!idm_.owns_lock()||!native_scheduler::physical_owner(source_->id))
      reject("actual Native queue source actor/cut revoked");
    const auto* actual=idm::check_unlocked<named_thread<ppu_thread>>(source_->id);
    if(!actual||static_cast<const ppu_thread*>(actual)!=source_)reject("source PPU not in retained Native IDM cut");
  }
  ppu_thread& source()const{return *source_;}
  void release_idm(){if(idm_.owns_lock())idm_.unlock();}
  ppu_thread& receiver(s::Key key)const {
    verify();auto* cpu=idm::check_unlocked<named_thread<ppu_thread>>(key.ppu);
    if(!cpu)reject("receiver PPU absent from actual Native IDM cut");return *cpu;
  }
  stx::shared_ptr<lv2_event_queue> queue(s::Key key)const {
    verify();auto q=idm::get_unlocked<lv2_obj,lv2_event_queue>(key.queue);
    if(!q||q->id!=key.queue||q->type!=SYS_PPU_QUEUE)reject("receiver queue absent/foreign in actual Native IDM cut");
    return q;
  }
};
struct Mutation {
  NativeQueueSourceActor actor;
  std::optional<s::Ledger::WriteLease> write;
  Mutation(){std::string error;write=ledger().try_write(error);if(!write)reject(error);}
  void require(bool ok,const std::string& why){if(!ok)reject(why);}
  void require_source(ppu_thread& cpu){actor.verify();if(&actor.source()!=&cpu)reject("continuation phase belongs to a foreign Native PPU");}
};
std::mutex bindings_mutex;
std::map<std::uint32_t,s::Key> bindings;
s::Key lookup_ppu(std::uint32_t id){std::lock_guard lock(bindings_mutex);auto it=bindings.find(id);if(it==bindings.end())reject("config PPU continuation not bound");return it->second;}
}
bool enabled(){
  const char* value=std::getenv("EMUCAP_RPCS3_SYSIO_CONTINUATION");
  return value&&std::strcmp(value,"guest-10000-v1")==0&&native_scheduler::enabled()&&native_fxo_lifetime::enabled();
}
void bind(ppu_thread& source,std::uint32_t receiver,std::uint32_t queue){
  if(!enabled())return;Mutation m;m.require_source(source);const s::Key key{receiver,queue};
  (void)m.actor.receiver(key);(void)m.actor.queue(key);
  std::string error;m.require(m.write->bind(key,position(),error),error);
  {std::lock_guard lock(bindings_mutex);if(auto it=bindings.find(receiver);it!=bindings.end()&&it->second!=key)reject("config PPU binding changed");bindings[receiver]=key;}
}
struct CreationFrame::State {
  ppu_thread* source=nullptr;
  std::uint32_t queue=0,receiver=0;
  std::thread::id owner=std::this_thread::get_id();
  bool started=false,finished=false;
  void source_is(ppu_thread& cpu)const {
    if(owner!=std::this_thread::get_id()||source!=&cpu||
       cpu_thread::get_current<ppu_thread>()!=&cpu)
      reject("config creation frame belongs to a foreign Native PPU/thread");
  }
};
thread_local CreationFrame::State* CreationFrame::active_=nullptr;
CreationFrame::CreationFrame(ppu_thread& source,std::uint32_t queue){
  if(!enabled())return;
  if(active_)reject("nested config PPU creation frame");
  NativeQueueSourceActor actor;
  if(&actor.source()!=&source)reject("foreign config PPU creator");
  (void)actor.queue({0,queue});
  state_=std::make_unique<State>();state_->source=&source;state_->queue=queue;
  active_=state_.get();
}
CreationFrame::~CreationFrame(){
  if(!state_)return;
  if(active_!=state_.get()||state_->owner!=std::this_thread::get_id())std::terminate();
  active_=nullptr;
}
void after_ppu_create(ppu_thread& source,std::uint32_t receiver){
  if(!CreationFrame::active_)return;
  auto& frame=*CreationFrame::active_;frame.source_is(source);
  if(!enabled()||!receiver||frame.receiver||frame.started||frame.finished)
    reject("duplicate/revoked config child creation");
  {
    NativeQueueSourceActor actor;
    auto& child=actor.receiver({receiver,frame.queue});
    if(!(child.state & cpu_flag::stop))reject("config child already runnable before enrollment");
  }
  bind(source,receiver,frame.queue);
  frame.receiver=receiver;
}
void before_ppu_start(ppu_thread& source,std::uint32_t receiver){
  if(!CreationFrame::active_)return;
  auto& frame=*CreationFrame::active_;frame.source_is(source);
  if(!enabled()||frame.receiver!=receiver||!receiver||frame.started||frame.finished)
    reject("unbound/foreign/duplicate config child start");
  NativeQueueSourceActor actor;
  if(!(actor.receiver({receiver,frame.queue}).state & cpu_flag::stop))
    reject("config child stop flag removed before validated start");
  if(lookup_ppu(receiver)!=s::Key{receiver,frame.queue})reject("config child binding revoked before start");
  frame.started=true;
}
void CreationFrame::finish(std::uint32_t receiver){
  if(!state_)return;
  state_->source_is(*state_->source);
  if(active_!=state_.get()||state_->finished||!state_->started||state_->receiver!=receiver||!receiver)
    reject("returned config PPU differs from the enrolled/start-validated child");
  state_->finished=true;
}
void arm(ppu_thread& cpu,std::uint32_t queue){
  if(!enabled())return;Mutation m;const auto key=lookup_ppu(cpu.id);
  if(key.queue!=queue||&m.actor.receiver(key)!=&cpu||&m.actor.source()!=&cpu)reject("receive arm has foreign actual PPU/queue");
  std::string error;m.require(m.write->arm(key,position(),error),error);
}
error_code receive(ppu_thread& cpu,std::uint32_t queue){
  if(enabled())arm(cpu,queue);
  const auto result=sys_event_queue_receive(cpu,queue,vm::null,0);
  if(enabled()){
    Mutation m;m.require_source(cpu);std::string error;
    m.require(m.write->received(lookup_ppu(cpu.id),static_cast<u32>(static_cast<s32>(result)),position(),error),error);
  }
  return result;
}
struct QueueEffects::Impl {
  const std::thread::id owner=std::this_thread::get_id();
  std::unique_ptr<Mutation> mutation;
  s::Key key;stx::shared_ptr<lv2_event_queue> queue;
  std::unique_lock<::shared_mutex> lock;
  bool delivery=false;
  void require_owner()const {if(owner!=std::this_thread::get_id())reject("foreign thread cannot release/borrow a Native queue effect frame");}
  ~Impl(){if(owner!=std::this_thread::get_id())std::terminate();}
  Impl(s::Key k):mutation(std::make_unique<Mutation>()),key(k),queue(mutation->actor.queue(k)),lock(queue->mutex,std::try_to_lock){
    if(!lock.owns_lock())reject("config queue mutex busy; no blocking under retained IDM");
    auto& target=mutation->actor.receiver(key);
    // Before schedule() unlinks ANY waiter. Unknown/multiple receivers cannot
    // be selected and discovered too late after the Native mutation.
    if(auto* first=+queue->pq;first&&(first!=&target||target.next_cpu))reject("unknown/multiple config queue waiters before Native effects");
  }
};
QueueEffects::QueueEffects(lv2_event_queue& queue,s::Event){
  if(!enabled())return;const auto key=ledger().find_queue(queue.id);if(!key)return;
  impl_=std::make_unique<Impl>(*key);if(impl_->queue.get()!=&queue)reject("Native queue source pointer differs from pinned actual ID");
}
QueueEffects::QueueEffects(ppu_thread& cpu,std::uint32_t id){
  if(!enabled())return;const auto key=ledger().find_queue(id);if(!key)return;
  impl_=std::make_unique<Impl>(*key);
  if(&impl_->mutation->actor.source()!=&cpu||key->ppu!=cpu.id)reject("foreign config receiver before Native effects");
}
QueueEffects::~QueueEffects()=default;
bool QueueEffects::active()const{return impl_!=nullptr;}
bool QueueEffects::borrows(const lv2_event_queue* queue)const{
  if(!impl_)return false;impl_->mutation->actor.verify();
  return impl_->queue.get()==queue&&impl_->lock.owns_lock();
}
stx::shared_ptr<lv2_event_queue> QueueEffects::pinned_queue()const{
  if(!impl_)return {};impl_->mutation->actor.verify();return impl_->queue;
}
void QueueEffects::before_delivery(ppu_thread& cpu,s::Event event,s::Delivery kind){
  if(!impl_)return;auto& m=*impl_->mutation;m.actor.verify();
  if(&m.actor.receiver(impl_->key)!=&cpu)reject("actual selected receiver differs from enrolled target");
  std::string error;m.require(m.write->begin_delivery(impl_->key,event,kind,position(),error),error);impl_->delivery=true;
}
void QueueEffects::after_delivery(){
  if(!impl_)return;std::string error;
  impl_->mutation->actor.verify();
  if(!impl_->delivery)reject("Native delivery completion without pre-effect ledger");
  impl_->mutation->require(impl_->mutation->write->end_delivery(impl_->key,error),error);impl_->delivery=false;
}
void QueueEffects::release_before_wait(){if(impl_)impl_->require_owner();impl_.reset();}
void QueueEffects::release_native_locks(){
  if(!impl_)return;
  impl_->require_owner();
  if(impl_->lock.owns_lock())impl_->lock.unlock();
  impl_->mutation->actor.release_idm();
}

void delay(ppu_thread& cpu,std::uint64_t usec,bool retry){
  if(!enabled())return;const auto key=lookup_ppu(cpu.id);
  // Receive has actually woken; consume its Native SIGNAL/restore cpu_counter
  // BEFORE registering another LV2 sleep. Never check_state a suspended PPU.
  if(cpu.state&cpu_flag::suspend)reject("config delay entered before actual Native wake");
  cpu.check_state();
  if(cpu.is_stopped()||!native_scheduler::physical_owner(cpu.id))reject("config delay has no readmitted Core owner");
  const auto start=native_scheduler::guest_us();
  if(usec!=(retry?100u:10000u)||start>s::forever-usec)reject("config Guest delay overflow/kind");
  const auto expected_end=start+usec;
  {Mutation m;m.require_source(cpu);std::string error;
    if(!lv2_obj::sleep(cpu,usec))reject("actual LV2 sleep refused; no Core wait manufactured");
    if(cpu.start_time!=start||cpu.end_time!=expected_end)reject("actual Native sleep start/end differs from Guest deadline");
    m.require(m.write->delay(key,cpu.start_time,cpu.end_time,usec,retry,position(),error),error);
  }
  // No queue, Pad, ledger or IDM lock (nor Native source capability) survives
  // into Core prepare/commit/await. Wake does not clear/overwrite Native flags.
  const bool expired=native_scheduler::wait_timeout(cpu,usec);
  if(!expired)reject("config Guest delay woke before actual deadline or was cancelled");
  if(cpu.state&cpu_flag::suspend)reject("config deadline returned without actual Native awake");
  cpu.check_state();
  {Mutation m;m.require_source(cpu);std::string error;m.require(m.write->wake(key,native_scheduler::guest_us(),true,position(),error),error);}
}
bool notify(ppu_thread& cpu,std::uint64_t port,std::uint64_t state){
  if(!enabled())return cellPad_NotifyStateChange(port,state,false,true);
  Mutation m;m.require_source(cpu);const auto key=lookup_ppu(cpu.id);std::string error;
  std::unique_lock lock(pad::g_pad_mutex,std::try_to_lock);
  if(!lock.owns_lock())reject("actual Pad writer mutex busy before notify");
  m.require(m.write->notify_begin(key,position(),error),error);
  const bool ok=cellPad_NotifyStateChange(port,state,false,true);
  m.require(m.write->notify_result(key,ok,position(),error),error);return ok;
}
void skip_notify(ppu_thread& cpu){
  if(!enabled())return;Mutation m;m.require_source(cpu);const auto key=lookup_ppu(cpu.id);std::string error;
  m.require(m.write->skip_notify(key,position(),error),error);
}
void finish(ppu_thread& cpu){if(!enabled())return;Mutation m;m.require_source(cpu);std::string error;m.require(m.write->finish(lookup_ppu(cpu.id),static_cast<u32>(cpu.gpr[3]),true,position(),error),error);}
void stopping(ppu_thread& source,std::uint32_t receiver,std::uint32_t queue){if(!enabled())return;Mutation m;m.require_source(source);std::string error;m.require(m.write->finish({receiver,queue},0,false,position(),error),error);}

struct CaptureLease::Impl {
  const std::thread::id owner=std::this_thread::get_id();bool revoked=false;
  s::Origin origin;std::function<bool(std::string&)> held;
  std::unique_ptr<ConfigHold> config;
  stx::shared_ptr<lv2_event_queue> queue;
  const ppu_thread* ppu=nullptr;
  std::unique_lock<::shared_mutex> queue_lock;
  std::shared_lock<::shared_mutex> pad_lock;
  std::optional<s::Ledger::ReadLease> read;
  const native_root::NativeIdentityCut* cut=nullptr;
  ~Impl(){if(owner!=std::this_thread::get_id())std::terminate();}
};
CaptureLease::CaptureLease()=default;CaptureLease::~CaptureLease()=default;
bool CaptureLease::check(std::string& error){
  if(!impl_||impl_->owner!=std::this_thread::get_id()){error="sys_io capture used from foreign thread or empty frame";return false;}
  if(impl_->revoked){error="sys_io capture frame was revoked";return false;}
  if(!impl_->held(error)||!impl_->read->check(impl_->origin,error)||!impl_->held(error)){impl_->revoked=true;return false;}
  return true;
}
bool CaptureLease::snapshot(s::Snapshot& output,std::string& error){
  if(!check(error))return false;
  // Use actual per-actor Core fields, not a count/hash or an input-time guess.
  const auto words=native_scheduler::semantic_words();std::vector<s::CoreActor> actors;
  const auto& cfg=impl_->config->fields();
  if(cfg.ppu){
    s::CoreActor actor;actor.ppu=cfg.ppu;bool phase=false,deadline=false,transition=false;
    const auto prefix="scheduler.actor."+std::to_string(cfg.ppu)+".";
    for(const auto& [name,value]:words){
      if(name==prefix+"phase"){actor.phase=static_cast<s::ActorPhase>(value);phase=true;}
      if(name==prefix+"deadline"){actor.deadline=value;deadline=true;}
      if(name=="scheduler.transaction.actor"){actor.transition=value;transition=true;}
    }
    if(!phase||!deadline||!transition){error="actual sys_io Core actor projection unavailable";return false;}
    actors.push_back(actor);
  }
  s::Snapshot staged;if(!impl_->read->capture(actors,staged,error)||!check(error))return false;
  if(cfg.counter&&(!cfg.ppu||!cfg.queue||staged.records.size()!=1||staged.records[0].key!=s::Key{cfg.ppu,cfg.queue})){
    error="actual libio configuration does not match retained continuation";return false;
  }
  for(const auto& record:staged.records){
    if(!impl_->queue||!impl_->ppu||!impl_->queue->exists){error="sys_io actual retained queue/PPU is unavailable";return false;}
    if(record.phase==s::Phase::receive_armed&&(+impl_->queue->pq!=impl_->ppu||!impl_->queue->events.empty())){
      error="sys_io armed receipt has no matching actual Native waiter";return false;
    }
    if(record.pending){
      const auto& cpu=*impl_->ppu;
      if(cpu.gpr[4]!=record.event.source||cpu.gpr[5]!=record.event.data1||cpu.gpr[6]!=record.event.data2||cpu.gpr[7]!=record.event.data3||
          cpu.start_time!=record.start_us||cpu.end_time!=record.end_us){error="sys_io actual PPU payload/start/end differs from its continuation";return false;}
    }
  }
  if(!check(error))return false;
  output=std::move(staged);return true;
}
bool CaptureLease::diagnostic(DiagnosticNative& output,std::string& error) {
  if(!check(error))return false;
  DiagnosticNative value;const auto& cfg=impl_->config->fields();
  value.config_present=cfg.present;value.config_counter=cfg.counter;value.ppu=cfg.ppu;value.queue=cfg.queue;
  if(impl_->ppu) {
    for(unsigned i=0;i<4;++i)value.gpr[i]=impl_->ppu->gpr[4+i];
    value.start=impl_->ppu->start_time;value.end=impl_->ppu->end_time;
  }
  if(impl_->queue) {
    value.queue_exists=impl_->queue->exists;value.spu_waiter=impl_->queue->sq!=nullptr;
    if(impl_->queue->pq) {
      // The existing snapshot validation only supports this exact config waiter.
      if(impl_->queue->pq!=impl_->ppu){error="foreign actual config queue waiter";return false;}
      value.ppu_waiter=impl_->ppu->id;
    }
    for(const auto& e:impl_->queue->events)value.events.push_back({std::get<0>(e),std::get<1>(e),std::get<2>(e),std::get<3>(e)});
  }
  const auto words=native_scheduler::semantic_words();value.core.ppu=cfg.ppu;
  const auto prefix="scheduler.actor."+std::to_string(cfg.ppu)+".";
  bool phase=false,deadline=false,transition=false;
  for(const auto& [key,v]:words) {
    if(key==prefix+"phase"){value.core.phase=static_cast<s::ActorPhase>(v);phase=true;}
    if(key==prefix+"deadline"){value.core.deadline=v;deadline=true;}
    if(key=="scheduler.transaction.actor"){value.core.transition=v;transition=true;}
  }
  if(cfg.ppu&&(!phase||!deadline||!transition)){error="actual config Core diagnostic unavailable";return false;}
  if(!check(error))return false;
  output=std::move(value);return true;
}
bool try_capture(const native_root::NativeIdentityCut& cut,const observe::Partial& source,
    const std::function<bool()>& frozen,CaptureLease& output,std::string& error){
  if(output.impl_){error="sys_io capture already retains a lease";return false;}
  if(!enabled()){error="sys_io continuation source hooks/profile not enabled";return false;}
  const auto& o=source.identity_origin;const s::Origin origin{o.generation,o.serial,o.reader,o.idm_lock};
  if(!cut.actual(o,error))return false;
  auto state=std::make_unique<CaptureLease::Impl>();state->origin=origin;state->cut=&cut;
  auto boundary=std::make_shared<observation_guard::Guard<&::rsx::get_current_renderer>>(o.generation,frozen);
  const auto retained=native_lifecycle::retain_capture(cut,source,[boundary]{std::string why;return boundary->check(why);});
  state->held=[retained,origin](std::string& why){
    if(!retained(origin,why))return false;
    native_profile::Receipt birth;
    if(!native_profile::read(birth,why)||Emu.DeserialManager()){why="sys_io actual sealed profile/NoRestore proof unavailable";return false;}
    return retained(origin,why);
  };
  if(!state->held(error))return false;
  state->config=try_config_hold(error);if(!state->held(error)||!state->config)return false;
  const auto& cfg=state->config->fields();
  if(cfg.ppu){state->ppu=idm::check_unlocked<named_thread<ppu_thread>>(cfg.ppu);if(!state->ppu){error="config PPU reference retired/unknown";return false;}}
  if(cfg.queue){
    state->queue=idm::get_unlocked<lv2_obj,lv2_event_queue>(cfg.queue);
    if(!state->queue){error="config queue reference retired/unknown";return false;}
    state->queue_lock=std::unique_lock<::shared_mutex>(state->queue->mutex,std::try_to_lock);
    if(!state->queue_lock.owns_lock()){error="actual config queue mutex busy at capture";return false;}
  }
  state->pad_lock=std::shared_lock<::shared_mutex>(pad::g_pad_mutex,std::try_to_lock);
  if(!state->pad_lock.owns_lock()){error="actual Pad mutex busy at continuation capture";return false;}
  const auto actual=[&cut,o,boundary](const s::Origin& requested,std::string& why){
    return requested==s::Origin{o.generation,o.serial,o.reader,o.idm_lock}&&cut.actual(o,why)&&boundary->actual(why)&&cut.actual(o,why);
  };
  state->read=ledger().try_read(origin,actual,retained,error);if(!state->read||!state->held(error))return false;
  output.impl_=std::move(state);return true;
}
}
