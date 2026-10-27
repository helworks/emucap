// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_sysio_continuation.h"
#include "fxo_lifecycle_gate.h"
#include <map>
#include <mutex>
#include <thread>
#include <utility>
namespace emucap_rpcs3::sysio_continuation {
namespace {bool fail(std::string& e,const char* why){e=why;return false;}}
struct Ledger::Impl {
  std::mutex mutex;fxo_lifecycle::Gate gate;std::map<std::uint32_t,Record> records;
  Impl(){std::string error;if(!gate.bind(this,error))std::terminate();}
};
struct Ledger::WriteLease::State {
  std::shared_ptr<Impl> ledger;fxo_lifecycle::Gate::Operation operation;
  const std::thread::id owner=std::this_thread::get_id();
  State(std::shared_ptr<Impl> l,fxo_lifecycle::Gate::Operation&& op):ledger(std::move(l)),operation(std::move(op)){}
  ~State(){if(owner!=std::this_thread::get_id())std::terminate();}
  Record* get(Key key,std::string& error){
    if(owner!=std::this_thread::get_id()){error="sys_io writer used on foreign thread";return nullptr;}
    auto it=ledger->records.find(key.ppu);
    if(it==ledger->records.end()||it->second.key!=key){error="sys_io continuation PPU/queue is foreign or unbound";return nullptr;}
    return &it->second;
  }
};
struct Ledger::ReadLease::State {
  std::shared_ptr<Impl> ledger;fxo_lifecycle::Gate::Reader reader;Origin expected;
  Verify actual,retained;const std::thread::id owner=std::this_thread::get_id();bool revoked=false;
  State(std::shared_ptr<Impl> l,fxo_lifecycle::Gate::Reader&& r,Origin o,Verify a,Verify v)
    :ledger(std::move(l)),reader(std::move(r)),expected(o),actual(std::move(a)),retained(std::move(v)){}
  ~State(){if(owner!=std::this_thread::get_id())std::terminate();}
};
Ledger::Ledger():impl_(std::make_shared<Impl>()){}
Ledger::~Ledger()=default;
Ledger::WriteLease::WriteLease(std::unique_ptr<State> s):state_(std::move(s)){}
Ledger::WriteLease::WriteLease(WriteLease&&)noexcept=default;
Ledger::WriteLease& Ledger::WriteLease::operator=(WriteLease&&)noexcept=default;
Ledger::WriteLease::~WriteLease()=default;
Ledger::ReadLease::ReadLease(std::unique_ptr<State> s):state_(std::move(s)){}
Ledger::ReadLease::ReadLease(ReadLease&&)noexcept=default;
Ledger::ReadLease& Ledger::ReadLease::operator=(ReadLease&&)noexcept=default;
Ledger::ReadLease::~ReadLease()=default;
std::optional<Ledger::WriteLease> Ledger::try_write(std::string& error){
  auto op=impl_->gate.try_enter(impl_.get(),error);if(!op)return {};
  return WriteLease(std::make_unique<WriteLease::State>(impl_,std::move(*op)));
}
std::optional<Key> Ledger::find_queue(std::uint32_t id)const {
  std::lock_guard lock(impl_->mutex);
  for(const auto& [ppu,r]:impl_->records)if(r.key.queue==id)return r.key;
  return {};
}
bool Ledger::WriteLease::bind(Key key,Owner owner,std::string& error){
  if(!state_||state_->owner!=std::this_thread::get_id()||!key.ppu||!key.queue||!owner.actor)
    return fail(error,"sys_io bind lacks an actual PPU/queue/owner");
  std::lock_guard lock(state_->ledger->mutex);
  for(const auto& [id,r]:state_->ledger->records){
    if(r.key==key)return true;
    if(id==key.ppu||r.key.queue==key.queue)return fail(error,"sys_io continuation binding is duplicated or aliased");
  }
  Record r;r.key=key;r.owner=owner;state_->ledger->records.emplace(key.ppu,r);error.clear();return true;
}
#define SYSIO_RECORD() if(!state_)return fail(error,"empty sys_io writer"); \
  std::lock_guard lock(state_->ledger->mutex);auto* r=state_->get(key,error);if(!r)return false
bool Ledger::WriteLease::arm(Key key,Owner owner,std::string& error){
  SYSIO_RECORD();
  if(r->phase!=Phase::bound&&r->phase!=Phase::notify_done)return fail(error,"sys_io receive would overwrite an unconsumed continuation");
  if(!owner.actor)return fail(error,"sys_io receive owner missing");
  r->phase=Phase::receive_armed;r->owner=owner;r->pending=false;r->event={};r->delivery=Delivery::none;
  r->start_us=r->end_us=r->requested_us=0;r->receive_result=0;r->receive_returned=false;r->notify_ok=r->notify_invoked=false;error.clear();return true;
}
bool Ledger::WriteLease::begin_delivery(Key key,Event event,Delivery kind,Owner owner,std::string& error){
  SYSIO_RECORD();
  if(r->phase!=Phase::receive_armed||r->pending||kind==Delivery::none||!owner.actor)
    return fail(error,"sys_io delivery has no armed actual receiver");
  r->phase=Phase::delivery_active;r->pending=true;r->event=event;r->delivery=kind;r->owner=owner;error.clear();return true;
}
bool Ledger::WriteLease::end_delivery(Key key,std::string& error){
  SYSIO_RECORD();if(r->phase!=Phase::delivery_active)return fail(error,"sys_io delivery completion without active Native effects");
  r->phase=Phase::event_delivered;error.clear();return true;
}
bool Ledger::WriteLease::received(Key key,std::uint32_t result,Owner owner,std::string& error){
  SYSIO_RECORD();if(!owner.actor)return fail(error,"sys_io receive result has no actual Native owner");
  if(!result&&(r->phase!=Phase::event_delivered||!r->pending))return fail(error,"successful sys_io receive has no actual delivered event");
  r->receive_result=result;r->receive_returned=true;r->owner=owner;
  if(result)r->phase=Phase::stopping;
  error.clear();return true;
}
bool Ledger::WriteLease::delay(Key key,std::uint64_t start,std::uint64_t end,std::uint64_t requested,bool retry,Owner owner,std::string& error){
  SYSIO_RECORD();
  if(!r->pending||!r->receive_returned||r->receive_result||!owner.actor||requested!=(retry?100u:10000u)||end<start||end-start!=requested||end>forever/80||
     r->phase!=(retry?Phase::notify_ready:Phase::event_delivered))
    return fail(error,"sys_io delay disagrees with actual Native start/end or continuation phase");
  r->phase=retry?Phase::retry_blocked:Phase::delay_blocked;r->start_us=start;r->end_us=end;r->requested_us=requested;r->owner=owner;error.clear();return true;
}
bool Ledger::WriteLease::wake(Key key,std::uint64_t now,bool deadline,Owner owner,std::string& error){
  SYSIO_RECORD();
  if((r->phase!=Phase::delay_blocked&&r->phase!=Phase::retry_blocked)||!deadline||now<r->end_us||!owner.actor)
    return fail(error,"sys_io logical sleep has not reached its actual Guest deadline");
  r->phase=Phase::notify_ready;r->owner=owner;error.clear();return true;
}
bool Ledger::WriteLease::notify_begin(Key key,Owner owner,std::string& error){
  SYSIO_RECORD();if(r->phase!=Phase::notify_ready||!r->pending||!owner.actor)return fail(error,"sys_io notify before Guest wait/readmission");
  r->phase=Phase::notify_active;r->notify_invoked=true;r->owner=owner;error.clear();return true;
}
bool Ledger::WriteLease::notify_result(Key key,bool ok,Owner owner,std::string& error){
  SYSIO_RECORD();if(r->phase!=Phase::notify_active||!owner.actor)return fail(error,"sys_io notify result without actual call");
  r->notify_ok=ok;r->pending=!ok;r->phase=ok?Phase::notify_done:Phase::notify_ready;r->owner=owner;error.clear();return true;
}
bool Ledger::WriteLease::finish(Key key,std::uint32_t result,bool terminal,Owner owner,std::string& error){
  SYSIO_RECORD();r->exit_result=result;r->phase=terminal?Phase::finished:Phase::stopping;r->owner=owner;error.clear();return true;
}
bool Ledger::WriteLease::skip_notify(Key key,Owner owner,std::string& error){
  SYSIO_RECORD();
  if(r->phase!=Phase::notify_ready||r->event.data1==1||!r->pending||!owner.actor)return fail(error,"sys_io notification cannot be acknowledged without actual call");
  r->pending=false;r->notify_invoked=r->notify_ok=false;r->phase=Phase::notify_done;r->owner=owner;error.clear();return true;
}
#undef SYSIO_RECORD
std::optional<Ledger::ReadLease> Ledger::try_read(const Origin& origin,Verify actual,Verify retained,std::string& error){
  if(!origin.generation||!origin.serial||!origin.reader||!origin.idm_lock||!actual||!retained){error="sys_io capture origin/actual cut unavailable";return {};}
  auto token=impl_->gate.try_read(impl_.get(),error);if(!token)return {};
  ReadLease read(std::make_unique<ReadLease::State>(impl_,std::move(*token),origin,std::move(actual),std::move(retained)));
  if(!read.check(origin,error))return {};
  return read;
}
bool Ledger::ReadLease::check(const Origin& requested,std::string& error){
  if(!state_||state_->owner!=std::this_thread::get_id())return fail(error,"sys_io read lease used on foreign thread");
  auto& s=*state_;if(s.revoked)return fail(error,"sys_io capture lease was revoked");
  const auto actual=[&]{return requested==s.expected&&s.reader.valid()&&s.actual(s.expected,error);};
  bool accepted=false,valid=false;
#if defined(__cpp_exceptions)
  try {
#endif
    valid=actual();if(valid){accepted=s.retained(s.expected,error);valid=actual();} // SYSIO_RETAINED_POSTCHECK
#if defined(__cpp_exceptions)
  }catch(...){s.revoked=true;return fail(error,"sys_io capture verifier threw");}
#endif
  if(!valid||!accepted){s.revoked=true;if(error.empty())error="sys_io current capture provenance or physical lease revoked";return false;}
  error.clear();return true;
}
bool Ledger::ReadLease::capture(std::span<const CoreActor> actors,Snapshot& output,std::string& error){
  if(!state_||!check(state_->expected,error))return false;
  Snapshot candidate;
  {std::lock_guard lock(state_->ledger->mutex);for(const auto& [id,r]:state_->ledger->records){
    const CoreActor* actor=nullptr;
    for(const auto& a:actors)if(a.ppu==id){if(actor)return fail(error,"duplicate sys_io Core actor proof");actor=&a;}
    if(!actor||actor->transition)return fail(error,"sys_io current Core actor/settled wait proof unavailable");
    const bool receiving=r.phase==Phase::receive_armed&&!r.pending&&actor->phase==ActorPhase::blocked&&actor->deadline==forever;
    const bool sleeping=(r.phase==Phase::delay_blocked||r.phase==Phase::retry_blocked)&&r.pending&&actor->phase==ActorPhase::blocked&&actor->deadline==r.end_us*80;
    const bool done=r.phase==Phase::finished&&actor->phase==ActorPhase::done;
    if(!receiving&&!sleeping&&!done)return fail(error,"sys_io transient/Native continuation has no complete canonical phase");
    candidate.records.push_back(r);
  }}
  if(!check(state_->expected,error))return false;
  output=std::move(candidate);error.clear();return true;
}
}
