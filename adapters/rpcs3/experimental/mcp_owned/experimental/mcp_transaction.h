// MCP tuple/journal transaction only. Native admission stays with its actual cut.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifndef EMUCAP_RPCS3_MCP_TRANSACTION_V1_H
#define EMUCAP_RPCS3_MCP_TRANSACTION_V1_H
#include "emucap_producer.h"
#include "emucap_rpcs3_replay_session.h"
#include <atomic>
#include <limits>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <type_traits>

namespace emucap_rpcs3::mcp {
using Position=emucap_rpcs3_replay::Position;
using Event=emucap_rpcs3_replay::Event;
using Journal=emucap_rpcs3_replay::ReplaySession;
using CommonReceipt=emucap_producer::InputReceipt;
using Target=emucap_producer::InputTarget;
enum class Phase { initial, live, replaying, restored, closed };
struct Backing {std::atomic<bool>* active{};std::atomic<uint32_t>* d1{};std::atomic<uint32_t>* d2{};};
struct Stamp {
  uint64_t generation{};Position position;
  const void* coordinator{};const void* renderer{};const void* frame{};
  std::thread::id owner;
};
inline bool same(Position a,Position b) noexcept{return a.tick==b.tick&&a.actor==b.actor&&a.sequence==b.sequence;}
inline bool same(Target a,Target b) noexcept{return a.storage==b.storage&&a.producer==b.producer&&a.backend==b.backend&&a.session==b.session;}
inline bool same(const Stamp& a,const Stamp& b) noexcept{return a.generation==b.generation&&same(a.position,b.position)&&a.coordinator==b.coordinator&&a.renderer==b.renderer&&a.frame==b.frame&&a.owner==b.owner;}
struct Tuple {
  bool active{};uint32_t d1{},d2{};uint64_t mask{};
  Phase phase=Phase::initial;uint64_t transaction{};Position event_position;
  CommonReceipt common; // host provenance only; pointers never become Guest words.
};
struct Origin {uint64_t generation{},serial{};const void* reader{};const void* idm_lock{};};
struct Observation {Origin origin;Tuple tuple;bool complete=false;};
inline void digital(uint64_t mask,uint32_t& d1,uint32_t& d2) noexcept {
  constexpr uint32_t one[16]={0,0,0,0,0,0,0,0,1,8,2,4,16,32,64,128};
  constexpr uint32_t two[16]={64,32,128,16,4,8,1,2,0,0,0,0,0,0,0,0};
  d1=0;d2=0;for(unsigned i=0;i<16;++i)if(mask&(uint64_t{1}<<i)){d1|=one[i];d2|=two[i];}
}
class Gate;
struct Life {
  std::atomic<bool> alive{true};
  Gate* gate{};Stamp stamp;Target target;
  const void* cut{};bool(*actual)(const void*,std::string&){};
  bool(*verify)(const void*,std::string&){};
  bool(*same_cut)(const void*,const Stamp&){};
};
class ReadBorrow {
  friend class Gate;friend class WriteBorrow;
  std::shared_ptr<Life> life_;
  explicit ReadBorrow(std::shared_ptr<Life> life):life_(std::move(life)){}
public:
  ReadBorrow()=default;
  bool check(std::string&) const;
  bool verify(std::string&) const;
  const Stamp* stamp() const noexcept{return life_?&life_->stamp:nullptr;}
};
class WriteBorrow {
  friend class Gate;
  std::shared_ptr<Life> life_;
  explicit WriteBorrow(std::shared_ptr<Life> life):life_(std::move(life)){}
public:
  WriteBorrow()=default;
  bool check(std::string&) const;
  bool verify(std::string&) const;
  ReadBorrow read() const {return ReadBorrow(life_);}
};
class Gate {
  friend class ReadBorrow;friend class WriteBorrow;
  std::shared_mutex mutex_;
  Target target_;Backing backing_;bool starting_=false,open_=false,closed_=false;
  Tuple tuple_;Journal journal_;uint64_t revision_=0;
  inline static thread_local Gate* owned_=nullptr;
  static bool fail(std::string& e,const char* why){e=why;return false;}
  bool tuple_actual(std::string& error) const {
    return (backing_.active&&backing_.d1&&backing_.d2&&
      backing_.active->load()==tuple_.active&&backing_.d1->load()==tuple_.d1&&backing_.d2->load()==tuple_.d2)
      ||fail(error,"MCP actual tuple changed outside its retained transaction");
  }
  bool life_actual(const Life& life,std::string& error) const {
    if(!life.alive.load(std::memory_order_acquire)||life.gate!=this||owned_!=this||
       life.stamp.owner!=std::this_thread::get_id()||!open_||closed_||!same(life.target,target_))
      return fail(error,"MCP borrow stale/foreign/thread/session invalid");
    if(!life.same_cut||!life.same_cut(life.cut,life.stamp)||!life.actual||!life.actual(life.cut,error))return false;
    return life.same_cut(life.cut,life.stamp)&&tuple_actual(error);
  }
public:
  class Writer {
    friend class Gate;
    Gate* gate_{};std::unique_lock<std::shared_mutex> lock_;std::shared_ptr<Life> life_;
  public:
    Writer()=default;Writer(const Writer&)=delete;Writer& operator=(const Writer&)=delete;
    ~Writer(){if(life_){if(life_->stamp.owner!=std::this_thread::get_id())std::terminate();life_->alive.store(false,std::memory_order_release);owned_=nullptr;}}
    bool check(std::string& error) const{return gate_&&life_&&gate_->life_actual(*life_,error);}
    bool verify(std::string& error)const{return check(error)&&life_->verify&&life_->verify(life_->cut,error)&&check(error);}
    WriteBorrow borrow() const{return WriteBorrow(life_);}
    Journal& journal(){return gate_->journal_;} // scope-bound; production passes only validated borrows.
    Tuple snapshot() const{return gate_->tuple_;}
    Target target() const noexcept{return life_?life_->target:Target{};}
    uint64_t revision() const noexcept{return gate_->revision_;}
  };
  class Reader {
    friend class Gate;
    Gate* gate_{};std::shared_lock<std::shared_mutex> lock_;std::thread::id owner_;
  public:
    Reader()=default;Reader(const Reader&)=delete;Reader& operator=(const Reader&)=delete;
    ~Reader(){if(gate_){if(owner_!=std::this_thread::get_id())std::terminate();owned_=nullptr;}}
    bool check(std::string& error)const{return gate_&&owner_==std::this_thread::get_id()&&owned_==gate_&&gate_->open_&&!gate_->closed_&&gate_->tuple_actual(error);}
    Tuple snapshot()const{return gate_->tuple_;}
    Target target()const noexcept{return gate_?gate_->target_:Target{};}
    const Journal& journal()const{return gate_->journal_;}
  };
  struct Publication {
    Writer writer;
    emucap_producer::InputWriter common;
    CommonReceipt receipt;
  }; // Common then Gate release, AFTER the actual ticket/return publication.
  bool starting(Target target,Backing backing,std::string& error){
    if(owned_)return fail(error,"reentrant MCP lifecycle ingress");
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if(starting_||open_||closed_||!target.storage||!target.producer||!target.backend||!target.session||
       !backing.active||!backing.d1||!backing.d2||backing.active->load()||backing.d1->load()||backing.d2->load())
      return fail(error,"unknown/duplicate MCP starting session or nonpristine actual backing");
    target_=target;backing_=backing;starting_=true;error.clear();return true;
  }
  template<class Cut> bool activate(const Cut& cut,Target actual,std::string& error){
    if(owned_)return fail(error,"reentrant MCP activation");
    if(!cut.check(error))return false;
    std::unique_lock<std::shared_mutex> lock(mutex_,std::try_to_lock);
    if(!lock.owns_lock())return fail(error,"MCP activation busy");
    if(!starting_||open_||closed_||actual.storage!=target_.storage||actual.producer!=target_.producer||
       actual.backend!=target_.backend||!actual.session||!cut.check(error))return fail(error,"MCP activation lacks actual owner/session boundary");
    target_=actual;open_=true;tuple_.active=true;backing_.active->store(true);error.clear();return true;
  }
  template<class Cut> bool enter(const Cut& cut,Writer& output,std::string& error){
    if(owned_||output.gate_)return fail(error,"public MCP writer cannot reenter/borrow implicitly");
    const auto stamp=cut.stamp();
    if(!stamp.generation||!stamp.coordinator||!stamp.renderer||!stamp.frame||stamp.owner!=std::this_thread::get_id()||!cut.check(error))
      return fail(error,"MCP writer lacks actual owner boundary");
    auto life=std::make_shared<Life>();life->gate=this;life->stamp=stamp;life->cut=&cut;
    life->actual=[](const void* p,std::string& e){return static_cast<const Cut*>(p)->actual(e);};
    life->verify=[](const void* p,std::string& e){return static_cast<const Cut*>(p)->check(e);};
    life->same_cut=[](const void* p,const Stamp& expected){return same(static_cast<const Cut*>(p)->stamp(),expected);};
    std::unique_lock<std::shared_mutex> lock(mutex_,std::try_to_lock);
    if(!lock.owns_lock())return fail(error,"MCP transaction busy");
    if(!open_||closed_||!tuple_actual(error)||!cut.check(error)||!same(stamp,cut.stamp()))return fail(error,"MCP boundary/session revoked before writer");
    life->target=target_;output.gate_=this;output.life_=std::move(life);output.lock_=std::move(lock);owned_=this;
    error.clear();return true;
  }
  bool read(Reader& output,std::string& error){
    if(owned_||output.gate_)return fail(error,"MCP read requires explicit borrow under owner writer");
    std::shared_lock<std::shared_mutex> lock(mutex_,std::try_to_lock);
    if(!lock.owns_lock())return fail(error,"MCP read busy");
    if(!open_||closed_||!tuple_actual(error))return fail(error,"MCP session not open for read");
    output.gate_=this;output.owner_=std::this_thread::get_id();output.lock_=std::move(lock);owned_=this;error.clear();return true;
  }
  bool snapshot(const ReadBorrow& borrow,Tuple& output,std::string& error)const{
    if(!borrow.life_||borrow.life_->gate!=this||!borrow.check(error))return false;
    output=tuple_;return borrow.check(error);
  }
  bool consume(Tuple& output,std::string& error) {
    if(owned_)return fail(error,"consumer needs an explicit owner borrow");
    std::shared_lock<std::shared_mutex> lock(mutex_,std::try_to_lock);
    if(!lock.owns_lock()||!starting_||(!open_&&!closed_)||!tuple_actual(error))
      return fail(error,"MCP consumer lacks an actual current or closed session");
    // A stopped Producer really relinquishes its overlay. Capture/read leases
    // still reject closed sessions; this is only the Native cellPad consumer.
    output=tuple_;error.clear();return true;
  }
  const Journal* journal(const ReadBorrow& borrow,std::string& error)const{
    return borrow.life_&&borrow.life_->gate==this&&borrow.check(error)?&journal_:nullptr;
  }
  bool close(std::string& error){
    if(owned_)return fail(error,"MCP close must occur outside callback/retained lease");
    std::unique_lock<std::shared_mutex> lock(mutex_);closed_=true;open_=false;tuple_.phase=Phase::closed;
    if(starting_){tuple_.active=false;backing_.active->store(false);}
    // No join, callback, Native wake or arbitrary work while holding this lock.
    error.clear();return true;
  }
  bool live(Writer& writer,const emucap_producer::InputRequest& request,
            const emucap_producer::InputCommit& context,uint64_t frame,CommonReceipt& output,std::string& error){
    emucap_producer::InputWriter common;
    return live_retained(writer,request,context,frame,common,output,error);
  }
  bool live_retained(Writer& writer,const emucap_producer::InputRequest& request,
            const emucap_producer::InputCommit& context,uint64_t frame,
            emucap_producer::InputWriter& common,CommonReceipt& output,std::string& error){
    output={};if(!writer.check(error)||writer.gate_!=this||request.pointer.present||(request.mask&~uint64_t{0xffff})||
       tuple_.transaction==std::numeric_limits<uint64_t>::max())return fail(error,"unsupported MCP live request");
    if(!context.acquire(target_,request,emucap_producer::InputPurpose::live,common,error))return false;
    Event event;event.frame=frame;event.position=writer.life_->stamp.position;event.address=request.mask;
    Journal prepared=journal_; // throwing prepare: original journal/tuple/Common unchanged.
    if(!prepared.record(std::move(event),error)||!writer.verify(error))return false;
    uint32_t d1,d2;digital(request.mask,d1,d2);
    static_assert(std::is_nothrow_move_assignable<Journal>::value,"journal tail must not throw");
    journal_=std::move(prepared);++revision_;
    backing_.d1->store(d1);backing_.d2->store(d2);
    if(!common.commit(output))std::terminate(); // admitted, exact, current Common lease retained.
    tuple_.d1=d1;tuple_.d2=d2;tuple_.mask=request.mask;tuple_.phase=Phase::live;
    tuple_.event_position=writer.life_->stamp.position;tuple_.common=output;++tuple_.transaction;
    return true; // NO arbitrary callbacks/allocations after the first effect.
  }
  bool replay_input(const WriteBorrow& borrow,const Event& event,std::string& error){
    if(!borrow.life_||borrow.life_->gate!=this||!borrow.verify(error)||event.kind||event.region||!event.data.empty()||
       (event.address&~uint64_t{0xffff})||!same(event.position,borrow.life_->stamp.position)||
       tuple_.transaction==std::numeric_limits<uint64_t>::max())return fail(error,"unsupported/foreign MCP replay input");
    uint32_t d1,d2;digital(event.address,d1,d2);
    backing_.d1->store(d1);backing_.d2->store(d2);tuple_.d1=d1;tuple_.d2=d2;tuple_.mask=event.address;
    tuple_.phase=Phase::replaying;tuple_.common={};tuple_.event_position=event.position;++tuple_.transaction;
    return true; // journal already contains this event: never append it again.
  }
  bool restore_common(const WriteBorrow& borrow,const emucap_producer::InputCommit& context,
                      uint64_t mask,CommonReceipt& output,std::string& error){
    output={};if(!borrow.life_||borrow.life_->gate!=this||!borrow.check(error)||tuple_.mask!=mask||
       (mask&~uint64_t{0xffff}))return fail(error,"MCP restore is not at its actual applied target");
    emucap_producer::InputRequest request;request.mask=mask;emucap_producer::InputWriter common;
    if(!borrow.verify(error)||!context.acquire(target_,request,emucap_producer::InputPurpose::restore,common,error)||!borrow.check(error))return false;
    if(!common.commit(output))std::terminate();
    tuple_.common=output;tuple_.phase=Phase::restored;return true;
  }
  bool replace_journal(const WriteBorrow& borrow,Journal prepared,std::string& error){
    if(!borrow.life_||borrow.life_->gate!=this||!borrow.check(error))return false;
    journal_=std::move(prepared);++revision_;return true;
  }
};
inline bool ReadBorrow::check(std::string& error)const{
  if(!life_||!life_->alive.load(std::memory_order_acquire)||life_->stamp.owner!=std::this_thread::get_id()){
    error="missing/stale/foreign-thread MCP read borrow";return false;
  }
  return life_->gate->life_actual(*life_,error);
}
inline bool WriteBorrow::check(std::string& error)const{
  if(!life_||!life_->alive.load(std::memory_order_acquire)||life_->stamp.owner!=std::this_thread::get_id()){
    error="missing/stale/foreign-thread MCP write borrow";return false;
  }
  return life_->gate->life_actual(*life_,error);
}
inline bool ReadBorrow::verify(std::string& error)const{return check(error)&&life_->verify&&life_->verify(life_->cut,error)&&check(error);}
inline bool WriteBorrow::verify(std::string& error)const{return check(error)&&life_->verify&&life_->verify(life_->cut,error)&&check(error);}
// Producer globals can call cancel_pending again from their static destructor.
// Keep this process-lived like the actual FXO lifecycle gate, never an FXO or a
// destructible function-static mutex whose teardown can precede the Producer.
inline Gate& gate(){static auto* value=new Gate;return *value;}
class Replay {
  enum class State {idle,pending,restored,failed};
  std::atomic<State> state_{State::idle};
  std::atomic<bool> cancelled_{false};
  Target target_;
  emucap_producer::InputCommit context_;
  uint64_t mask_=0;
  CommonReceipt receipt_;
  std::string failure_;
  template<class Cut> struct Frame {
    const Cut& source;const std::atomic<bool>& cancelled;
    Stamp stamp()const{return source.stamp();}
    bool actual(std::string& error)const {
      if(cancelled.load(std::memory_order_acquire)){error="MCP replay cancelled";return false;}
      const bool held=source.actual(error);
      if(cancelled.load(std::memory_order_acquire)){error="MCP replay cancelled";return false;}
      return held;
    }
    bool check(std::string& error)const {
      if(!actual(error))return false;
      bool accepted=false;
#if defined(__cpp_exceptions)
      try {
#endif
        accepted=source.check(error);
#if defined(__cpp_exceptions)
      }catch(...){(void)actual(error);throw;}
#endif
      const bool held=actual(error);return accepted&&held;
    }
  };
  bool fail(std::string& error,const char* fallback) {
    if(error.empty())error=fallback;
    failure_=error;state_.store(State::failed,std::memory_order_release);return false;
  }
  bool preflight_context(const Gate::Writer& writer,const emucap_producer::InputCommit& context,
                         uint64_t mask,std::string& error)const {
    emucap_producer::InputRequest request;request.mask=mask;
    emucap_producer::InputWriter short_lease;
    return context.acquire(writer.target(),request,emucap_producer::InputPurpose::restore,short_lease,error)
      &&writer.check(error);
  }
  template<class Callback> bool callback(Gate::Writer& writer,Callback fn,std::string& error) {
#if defined(__cpp_exceptions)
    try {
#endif
      if(!writer.verify(error))return false;
      const bool accepted=fn();
      const bool held=writer.verify(error); // POST even false, FINAL or cancel.
      if(!accepted&&error.empty())error="MCP replay callback rejected";
      return accepted&&held;
#if defined(__cpp_exceptions)
    }catch(...){(void)writer.check(error);error="MCP replay callback threw";return false;}
#endif
  }
public:
  enum class Step {inactive,pending,restored,failed};
  template<class Cut> bool begin(Gate& gate,const Cut& cut,Target target,const std::vector<uint8_t>& bytes,
      uint64_t frame,const emucap_producer::InputCommit& context,std::string& error) {
    if(state_.load(std::memory_order_acquire)!=State::idle||cancelled_.load(std::memory_order_acquire)){
      error="duplicate/cancelled MCP replay begin";return false;
    }
    emucap_rpcs3_replay::Snapshot decoded;
    if(!emucap_rpcs3_replay::decode(bytes,decoded,error)||decoded.frame!=frame){
      if(error.empty())error="MCP replay outer frame mismatch";
      return false;
    }
    uint64_t mask=0;
    for(const auto& event:decoded.events){
      if(event.kind||event.region||!event.data.empty()||(event.address&~uint64_t{0xffff})){
        error="MCP replay RAM/unknown input event unsupported before effects";return false;
      }
      mask=event.address;
    }
    Journal prepared;if(!prepared.begin(bytes,frame,error))return false; // throwing prepare only
    Frame<Cut> actual{cut,cancelled_};Gate::Writer writer;
    if(!gate.enter(actual,writer,error))return false;
    if(state_.load(std::memory_order_acquire)!=State::idle){error="duplicate MCP replay begin";return false;}
    if(!same(target,writer.target())||!same(context.target(),target)){
      error="MCP replay begin requires its actual target/context";return false;
    }
    if(!writer.verify(error)||!preflight_context(writer,context,mask,error))return false;
    // The selected context is still pending. No callback/alloc after this tail;
    // target Common commit happens at its actual checkpoint BEFORE observation.
    if(!gate.replace_journal(writer.borrow(),std::move(prepared),error))return false;
    target_=target;context_=context;mask_=mask;receipt_={};failure_.clear();
    state_.store(State::pending,std::memory_order_release);error.clear();return true;
  }
  template<class Cut,class Capture,class Hold,class Notify> Step checkpoint(Gate& gate,const Cut& cut,uint64_t frame,
      Capture capture,Hold hold,Notify notify,std::string& error) {
    return checkpoint_with_frame(gate,cut,[frame]{return frame;},std::move(capture),std::move(hold),std::move(notify),error);
  }
  template<class Cut,class FrameNow,class Capture,class Hold,class Notify> Step checkpoint_with_frame(Gate& gate,const Cut& cut,
      FrameNow frame_now,Capture capture,Hold hold,Notify notify,std::string& error) {
    if(cancelled_.load(std::memory_order_acquire)){error="MCP replay cancelled";return Step::failed;}
    Frame<Cut> actual{cut,cancelled_};Gate::Writer writer;
    if(!gate.enter(actual,writer,error)){cancel();return Step::failed;}
    const auto state=state_.load(std::memory_order_acquire);
    if(state==State::idle){error.clear();return Step::inactive;}
    if(state==State::restored){error.clear();return Step::restored;}
    if(state==State::failed){error=failure_;return Step::failed;}
    uint64_t frame=0;
    if(!callback(writer,[&]{frame=frame_now();return true;},error)||
       !same(writer.target(),target_)||!preflight_context(writer,context_,mask_,error)){
      fail(error,"MCP replay restore context revoked");return Step::failed;
    }
    const auto write=writer.borrow();const auto read=write.read();
#if defined(__cpp_exceptions)
    try {
#endif
      const auto result=writer.journal().checkpoint(frame,actual.stamp().position,
        [&](const Event& event,std::string& why){return gate.replay_input(write,event,why);},
        [&](emucap_rpcs3_replay::ObservedWitness& observed,std::string& why){
          if(!gate.restore_common(write,context_,mask_,receipt_,why))return false;
          return callback(writer,[&]{return capture(read,observed,why);},why);
        },error);
      if(result==Journal::Checkpoint::failed){fail(error,"MCP replay checkpoint failed");return Step::failed;}
      if(result==Journal::Checkpoint::restored){
        if(!callback(writer,[&]{return hold(read,receipt_,error);},error)||
           !callback(writer,[&]{return notify(read,receipt_,error);},error)){
          fail(error,"MCP replay target publication rejected");return Step::failed;
        }
        state_.store(State::restored,std::memory_order_release);error.clear();return Step::restored;
      }
      return Step::pending;
#if defined(__cpp_exceptions)
    }catch(...){(void)writer.check(error);error="MCP replay checkpoint threw";fail(error,"checkpoint threw");return Step::failed;}
#endif
  }
  template<class Cut,class FrameNow,class Capture> bool save(Gate& gate,const Cut& cut,Target target,
      FrameNow frame_now,Capture capture,std::vector<uint8_t>& bytes,std::string& error) {
    bytes.clear();
    if(cancelled_.load(std::memory_order_acquire)){error="MCP replay save cancelled";return false;}
    Frame<Cut> actual{cut,cancelled_};Gate::Writer writer;
    if(!gate.enter(actual,writer,error))return false;
    const auto state=state_.load(std::memory_order_acquire);
    if(!same(writer.target(),target)||state==State::pending||state==State::failed){
      error="MCP replay save has no current complete journal/target";return false;
    }
    uint64_t frame=0;emucap_rpcs3_replay::ObservedWitness observed;
    const auto read=writer.borrow().read();
    if(!callback(writer,[&]{frame=frame_now();return true;},error)||
       !callback(writer,[&]{return capture(read,observed,error);},error))return false;
    std::vector<uint8_t> prepared;
    if(!writer.journal().save(frame,actual.stamp().position,observed,prepared,error)||!writer.verify(error))return false;
    bytes.swap(prepared);error.clear();return true; // noexcept owned-byte publication, no callback after swap.
  }
  template<class Cut,class FrameNow,class Capture,class Prepare> bool save_prepared(Gate& gate,const Cut& cut,Target target,
      FrameNow frame_now,Capture capture,Prepare prepare,std::vector<uint8_t>& bytes,std::string& error) {
    if(cancelled_.load(std::memory_order_acquire)){error="MCP replay save cancelled";return false;}
    Frame<Cut> actual{cut,cancelled_};Gate::Writer writer;
    if(!gate.enter(actual,writer,error))return false;
    const auto state=state_.load(std::memory_order_acquire);
    if(!same(writer.target(),target)||state==State::pending||state==State::failed){
      error="MCP replay save has no current complete journal/target";return false;
    }
    uint64_t frame=0;emucap_rpcs3_replay::ObservedWitness observed;
    const auto read=writer.borrow().read();
    if(!callback(writer,[&]{frame=frame_now();return true;},error)||
       !callback(writer,[&]{return capture(read,observed,error);},error))return false;
    std::vector<uint8_t> prepared;
    if(!writer.journal().save(frame,actual.stamp().position,observed,prepared,error))return false;
    std::vector<uint8_t> encoded;
    if(!callback(writer,[&]{return prepare(read,prepared,encoded,error);},error)||!writer.verify(error))return false;
    bytes.swap(encoded);error.clear();return true; // same writer/lifetimes through final byte publication.
  }
  void cancel() noexcept {cancelled_.store(true,std::memory_order_release);}
  bool active()const noexcept{return !cancelled_.load(std::memory_order_acquire)&&state_.load(std::memory_order_acquire)==State::pending;}
  Target target()const noexcept {
    return state_.load(std::memory_order_acquire)==State::idle?Target{}:target_;
  }
};
}
#endif
