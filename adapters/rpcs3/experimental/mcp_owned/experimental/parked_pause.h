// Source prototype. Platform is a private, concrete Native adapter in the
// copied TU; no caller-supplied verifier can enroll a production owner route.
#pragma once
#include <condition_variable>
#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
namespace emucap_rpcs3::parked_pause {
template<class Platform> class Gate {
public:
  using Reader=typename Platform::Reader;
  using Renderer=typename Platform::Renderer;
  struct Position {uint64_t tick,actor,sequence;};
  struct Origin {Renderer* renderer;const void* pause;uint64_t generation;Position position;uint64_t fxo_epoch;};
private:
  struct Epoch {
    Origin origin;uint64_t nonce=0,leases=0,holds=0;
    bool accepting=true,revoked=false,inside=false;
    std::string reason;
  };
  struct Local {
    Gate* gate;std::shared_ptr<Epoch> epoch;const Reader* reader;
    const std::thread::id thread=std::this_thread::get_id();
    bool primary=false,held=false,ready=false,live=true;
  };
  Platform& platform_;std::mutex& mutex_;std::condition_variable changed_;
  std::shared_ptr<Epoch> current_;uint64_t next_=0;bool stopped_=false;
  static bool fail(std::string& e,const char* why){e=why;return false;}
  void collect_locked(){if(current_&&!current_->leases&&!current_->inside)current_.reset();}
  void poison_locked(const std::shared_ptr<Epoch>& ep,const std::string& why){
    ep->revoked=true;ep->accepting=false;ep->reason=why;changed_.notify_all();
  }
  bool physical(const Origin& o,bool primary,std::string& e){
#if defined(__cpp_exceptions)
    try {return platform_.validate(o,primary,e);}catch(...){return fail(e,"actual pause query threw");}
#else
    return platform_.validate(o,primary,e);
#endif
  }
  bool local(Local& l,bool ack,std::string& e){
    if(!l.live||l.thread!=std::this_thread::get_id())return fail(e,"pause lease empty or foreign thread");
    auto ep=l.epoch;
    const auto direct=[&]{return platform_.reader(*l.reader,ep->origin.fxo_epoch)&&physical(ep->origin,l.primary,e)&&platform_.reader(*l.reader,ep->origin.fxo_epoch);};
    if(!direct()){std::lock_guard lock(mutex_);poison_locked(ep,e.empty()?"physical pause cut revoked":e);return false;}
    {
      std::lock_guard lock(mutex_);
      if(current_!=ep||ep->revoked||stopped_||!platform_.mailbox_locked(ep->origin.renderer,e)||
         platform_.holds(ep->origin.renderer)!=ep->holds){
        poison_locked(ep,e.empty()?"pause mailbox or native hold changed":e);return false;
      }
      if(ack&&(!l.held||!l.ready||!ep->inside||!platform_.ack(ep->origin.renderer)))return fail(e,"actual owner route/ACK not acquired");
    }
    if(!direct()){std::lock_guard lock(mutex_);poison_locked(ep,e.empty()?"final physical pause cut revoked":e);return false;}
    e.clear();return true;
  }
public:
  class Ticket {
    friend class Gate;std::weak_ptr<Epoch> epoch_;uint64_t nonce_=0;
  public:Ticket()=default;
  };
  class Lease {
    friend class Gate;std::unique_ptr<Local> local_;
    explicit Lease(std::unique_ptr<Local> l):local_(std::move(l)){}
    void cleanup(){if(!local_||!local_->live)return;if(local_->thread!=std::this_thread::get_id())std::terminate();std::string e;if(local_->held)unpause(e);release(e);}
  public:
    Lease()=default;~Lease(){cleanup();}
    Lease(Lease&&)=default;Lease& operator=(Lease&& other)noexcept {if(this!=&other){cleanup();local_=std::move(other.local_);}return *this;}
    Lease(const Lease&)=delete;Lease& operator=(const Lease&)=delete;
    bool check(std::string& e){return local_?local_->gate->local(*local_,true,e):fail(e,"empty pause lease");}
    bool take_renderer_hold(std::string& e){
      if(!local_||!local_->gate->local(*local_,false,e))return false;
      auto& l=*local_;auto& g=*l.gate;std::lock_guard lock(g.mutex_);auto ep=l.epoch;
      if(l.held)return fail(e,"duplicate native renderer hold");
      if(g.current_!=ep||ep->revoked||!g.platform_.mailbox_locked(ep->origin.renderer,e)||g.platform_.holds(ep->origin.renderer)!=ep->holds)return fail(e,"native renderer hold changed before increment");
      if(ep->holds>=std::numeric_limits<unsigned>::max()||!g.platform_.take(ep->origin.renderer)) {
        g.poison_locked(ep,"native renderer hold overflow");return fail(e,"native renderer hold overflow");
      }
      ++ep->holds;l.held=true;g.changed_.notify_all();e.clear();return true;
    }
    bool await_ack(std::string& e){
      if(!local_||!local_->held)return fail(e,"ACK wait requires own native hold");
      auto& l=*local_;auto& g=*l.gate;
      for(;;){
        if(!g.local(l,false,e))return false;
        {
          std::unique_lock lock(g.mutex_);
          if(l.epoch->inside&&g.platform_.ack(l.epoch->origin.renderer)){l.ready=true;}
          else {g.changed_.wait_for(lock,std::chrono::milliseconds(1));continue;}
        }
        return check(e);
      }
    }
    bool ticket(Ticket& out,std::string& e){
      if(!check(e))return false;
      auto& l=*local_;auto& g=*l.gate;std::lock_guard lock(g.mutex_);
      if(!l.primary||!l.epoch->accepting||l.epoch->revoked)return fail(e,"pause ticket issuer unavailable");
      out.epoch_=l.epoch;out.nonce_=l.epoch->nonce;return true;
    }
    bool unpause(std::string& e){
      if(!local_||!local_->live||local_->thread!=std::this_thread::get_id())return fail(e,"unpause on empty/foreign lease");
      auto& l=*local_;auto& g=*l.gate;std::lock_guard lock(g.mutex_);
      if(!l.held)return fail(e,"native hold already released");
      // Cleanup remains possible after revocation; caller still retains its
      // genuine local Reader, so this exact native object remains alive.
      const bool dropped=g.platform_.drop(l.epoch->origin.renderer);
      --l.epoch->holds;l.held=false;l.ready=false;g.changed_.notify_all();
      if(!dropped){g.stopped_=true;g.poison_locked(l.epoch,"native pause credit was removed by a foreign writer");return fail(e,"native pause credit lost; no decrement below zero");}
      return true;
    }
    bool release(std::string& e){
      if(!local_||!local_->live||local_->thread!=std::this_thread::get_id())return fail(e,"release on empty/foreign lease");
      auto& l=*local_;auto& g=*l.gate;std::lock_guard lock(g.mutex_);
      if(l.held)return fail(e,"release must follow own unpause");
      if(l.primary)l.epoch->accepting=false;
      --l.epoch->leases;l.live=false;g.collect_locked();g.changed_.notify_all();e.clear();return true;
    }
  };
  class OwnerEntry {
    friend class Gate;Gate* gate_=nullptr;std::shared_ptr<Epoch> epoch_;std::unique_ptr<Reader> reader_;
    std::thread::id thread_=std::this_thread::get_id();
    OwnerEntry(Gate& g,std::shared_ptr<Epoch> ep,std::unique_ptr<Reader> r):gate_(&g),epoch_(std::move(ep)),reader_(std::move(r)){}
  public:
    OwnerEntry(OwnerEntry&& other)noexcept:gate_(std::exchange(other.gate_,nullptr)),epoch_(std::move(other.epoch_)),reader_(std::move(other.reader_)),thread_(other.thread_){}
    OwnerEntry(const OwnerEntry&)=delete;OwnerEntry& operator=(const OwnerEntry&)=delete;
    ~OwnerEntry(){if(gate_){std::string e;finish(e);}}
    bool finish(std::string& e){
      if(!gate_||thread_!=std::this_thread::get_id())std::terminate();
      auto& g=*gate_;bool ok;
      {std::lock_guard lock(g.mutex_);ok=g.current_==epoch_&&epoch_->inside&&!epoch_->holds&&!g.platform_.ack(epoch_->origin.renderer);
       if(!ok)g.poison_locked(epoch_,"actual owner returned before native hold/ACK release");
       epoch_->inside=false;g.collect_locked();g.changed_.notify_all();}
      gate_=nullptr;reader_.reset();if(!ok)return fail(e,"owner pause route returned prematurely");e.clear();return true;
    }
  };
  Gate(Platform& p,std::mutex& mailbox):platform_(p),mutex_(mailbox){}
  bool prepare(const Reader& reader,const Origin& origin,Lease& out,std::string& e){
    if(out.local_&&out.local_->live)return fail(e,"pause output already owns a frame");
    if(!platform_.reader(reader,origin.fxo_epoch)||!physical(origin,true,e)||!platform_.reader(reader,origin.fxo_epoch))return false;
    std::shared_ptr<Epoch> ep;
    {std::unique_lock lock(mutex_,std::try_to_lock);if(!lock.owns_lock())return fail(e,"mailbox busy; no blocking admission");
     if(stopped_||current_||!platform_.mailbox_locked(origin.renderer,e)||platform_.holds(origin.renderer)||platform_.ack(origin.renderer))return fail(e,"parked owner unavailable or foreign native pause");
     if(next_==std::numeric_limits<uint64_t>::max())return fail(e,"pause nonce exhausted");
     ep=std::make_shared<Epoch>();ep->origin=origin;ep->nonce=++next_;ep->leases=1;current_=ep;}
    out=Lease(std::make_unique<Local>(Local{this,ep,&reader,std::this_thread::get_id(),true}));
    return local(*out.local_,false,e);
  }
  bool join(const Ticket& ticket,const Reader& reader,Lease& out,std::string& e){
    if(out.local_&&out.local_->live)return fail(e,"pause output already owns a frame");
    auto ep=ticket.epoch_.lock();if(!ep)return fail(e,"stale pause ticket");
    if(!platform_.reader(reader,ep->origin.fxo_epoch)||!physical(ep->origin,false,e))return false;
    {std::unique_lock lock(mutex_,std::try_to_lock);if(!lock.owns_lock())return fail(e,"mailbox busy; no blocking join");
     if(current_!=ep||ep->nonce!=ticket.nonce_||!ep->accepting||ep->revoked||!ep->inside||!platform_.ack(ep->origin.renderer))return fail(e,"pause ticket origin/owner route revoked");
     ++ep->leases;}
    out=Lease(std::make_unique<Local>(Local{this,ep,&reader,std::this_thread::get_id(),false}));
    return local(*out.local_,false,e);
  }
  std::optional<OwnerEntry> enter_owner(Renderer& owner,std::string& e){
    auto reader=platform_.owner_reader(e);if(!reader)return {};
    if(!platform_.owner_actual(&owner,e))return {};
    std::shared_ptr<Epoch> ep;
    {std::lock_guard lock(mutex_);ep=current_;if(!ep||ep->revoked||!ep->holds||ep->inside||!platform_.mailbox_locked(&owner,e)||ep->origin.renderer!=&owner){e="no matching actual parked pause request";return {};}}
    if(!platform_.reader(*reader,ep->origin.fxo_epoch)||!physical(ep->origin,false,e)||!platform_.owner_actual(&owner,e))return {};
    {std::lock_guard lock(mutex_);if(current_!=ep||ep->revoked||ep->inside||!platform_.mailbox_locked(&owner,e)){e="parked owner route changed";return {};}
     ep->inside=true;changed_.notify_all();}
    return OwnerEntry(*this,std::move(ep),std::move(reader));
  }
  // These two methods require the SAME mailbox mutex held by native work
  // admission. They cannot race prepare/deliver between check and publication.
  bool blocks_work_locked()const{return bool(current_)||stopped_;}
  bool blocks_work(){std::lock_guard lock(mutex_);return blocks_work_locked();}
  void revoke_locked(const char* why){stopped_=true;if(current_)poison_locked(current_,why);changed_.notify_all();}
  void revoke(const char* why){std::lock_guard lock(mutex_);revoke_locked(why);}
};
}
