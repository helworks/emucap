// SPDX-License-Identifier: BSD-3-Clause
// Deterministic, stack-preserving guest dispatcher. No wall clock participates.
#pragma once
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <vector>

namespace emucap_xenia {
class Scheduler {
 public:
  static constexpr uint64_t Forever = std::numeric_limits<uint64_t>::max();
  static constexpr uint32_t Timeout = 0x102, UserApc = 0xC0;
  enum class ObjectKind { ManualEvent, AutoEvent, Semaphore, Mutant };
  explicit Scheduler(uint64_t quantum = 256) : quantum_(quantum) {}
  static bool Enabled() {
    static bool enabled = [] { const char* p=std::getenv("EMUCAP_XENIA_DETERMINISTIC");
      return p && *p && !(p[0]=='0' && !p[1]); }();
    return enabled;
  }
  static Scheduler& Global() { static Scheduler s; return s; }
  void Register(uint32_t id, unsigned cpu, int priority, bool ready) {
    std::lock_guard<std::mutex> l(mu_);
    auto [it, inserted] = actors_.try_emplace(id);
    if (!inserted) return;
    auto& a=it->second; a.cpu=cpu%6; a.priority=priority;
    a.ready=ready; a.suspended=!ready; a.ticket=++sequence_; a.remaining=quantum_;
    Trace("register");cv_.notify_all();
  }
  void Configure(uint32_t id, unsigned cpu, int priority) {
    std::lock_guard<std::mutex> l(mu_); auto it=actors_.find(id);
    if (it!=actors_.end()) { it->second.cpu=cpu%6; it->second.priority=priority; }
  }
  void Ready(uint32_t id, bool ready=true) {
    std::lock_guard<std::mutex> l(mu_); auto it=actors_.find(id);
    if (it==actors_.end()) return;
    it->second.suspended=!ready;
    if (!it->second.wait && !it->second.exited) it->second.ready=ready;
    cv_.notify_all();
  }
  void Enter(uint32_t id) {
    std::unique_lock<std::mutex> l(mu_);
    if(host_depth_ && owner_!=id)throw std::logic_error("guest entry under foreign host critical region");
    auto it=actors_.find(id);
    if (it==actors_.end()) {
      Actor a; a.ticket=++sequence_; a.remaining=quantum_;
      it=actors_.emplace(id,std::move(a)).first;
    }
    current_=id;
    auto& a=it->second;
    if (owner_==id && a.depth) { ++a.depth; return; }
    if (!a.exited && !a.wait && !a.suspended) a.ready=true;
    for (;;) { Drive(l); if (owner_==id) break; cv_.wait(l); }
    a.depth=1;Trace("enter");
  }
  void Leave(uint32_t id) {
    std::unique_lock<std::mutex> l(mu_); auto& a=actors_.at(id);
    if (!a.depth || owner_!=id) throw std::logic_error("scheduler leave without token");
    if (--a.depth) return;
    a.ready=false; owner_=0; Drive(l); cv_.notify_all();
  }
  void Exit(uint32_t id) {
    std::unique_lock<std::mutex> l(mu_); auto it=actors_.find(id);
    if (it==actors_.end()) return;
    auto& a=it->second; a.exited=true; a.ready=false; a.depth=0;
    for (auto& item:objects_) if (item.second.owner==id) {
      item.second.owner=0; item.second.count=1; item.second.abandoned=true;
    }
    if (owner_==id) owner_=0;
    Wake(); Drive(l); cv_.notify_all();
  }
  bool Owns() { std::lock_guard<std::mutex> l(mu_); return owner_==current_ && owner_!=0; }
  uint64_t Now() const { std::lock_guard<std::mutex> l(mu_); return now_; }
  // Canonical continuation state. Never include native pointers, callback
  // addresses, current TLS, condition variables or completion arrival readiness.
  std::vector<uint64_t> SemanticWords() const {
    std::lock_guard<std::mutex> l(mu_);
    for(const auto& [key,e]:events_){(void)key;
      if(e.semantic.empty())throw std::logic_error("unmodeled pending scheduler event payload");
    }
    for(const auto& [id,p]:publications_){(void)id;
      if(p.semantic.empty())throw std::logic_error("unmodeled pending native publication request");
    }
    std::vector<uint64_t> out={0x58454e5343480002ull,quantum_,now_,sequence_,
      publication_sequence_,object_sequence_,owner_,cpu_cursor_,
      random_state_,random_word_,random_remaining_,random_bytes_,actors_.size()};
    auto word=[&](uint64_t v){out.push_back(v);};
    for(const auto& [id,a]:actors_){
      word(id);word(a.cpu);word(uint64_t(int64_t(a.priority)));word(a.ready);
      word(a.suspended);word(a.exited);word(a.alert);word(a.ticket);
      word(a.remaining);word(a.depth);word(a.wait!=nullptr);
      if(a.wait){const auto& r=*a.wait;
        word(r.all);word(r.alertable);word(r.done);word(r.deadline);
        word(r.sequence);word(r.result);word(bool(r.predicate));word(r.keys.size());
        for(auto key:r.keys)word(objects_.at(key).logical);
      }
    }
    std::map<uint64_t,const Object*> logical_objects;
    for(const auto& [key,o]:objects_){(void)key;logical_objects.emplace(o.logical,&o);}
    word(logical_objects.size());
    for(const auto& [id,ptr]:logical_objects){const auto& o=*ptr;
      word(id);word(uint64_t(o.kind));word(uint64_t(o.count));word(uint64_t(o.maximum));
      word(o.owner);word(o.recursion);word(o.abandoned);
    }
    word(events_.size());
    for(const auto& [key,e]:events_){
      word(key.first);word(key.second);word(e.id);word(e.period);
      word(e.semantic.size());for(auto value:e.semantic)word(value);
    }
    word(publications_.size());
    for(const auto& [id,p]:publications_){
      word(id);word(p.due);word(p.semantic.size());for(auto value:p.semantic)word(value);
    }
    return out;
  }

  // A logical byte stream shared by guest entropy exports. Buffering makes
  // request chunking irrelevant, and every continuation word is digestible.
  void RandomBytes(void* buffer,size_t size) {
    std::lock_guard<std::mutex> l(mu_);
    if(!current_ || owner_!=current_)throw std::logic_error("guest random without token");
    auto* out=static_cast<uint8_t*>(buffer);
    for(size_t i=0;i<size;++i){
      if(!random_remaining_){
        uint64_t z=(random_state_+=0x9e3779b97f4a7c15ull);
        z=(z^(z>>30))*0xbf58476d1ce4e5b9ull;
        z=(z^(z>>27))*0x94d049bb133111ebull;
        random_word_=z^(z>>31);random_remaining_=8;
      }
      out[i]=uint8_t(random_word_);random_word_>>=8;--random_remaining_;++random_bytes_;
    }
  }
  void EnterHostCritical() {++host_depth_;}
  void LeaveHostCritical() {
    if(!host_depth_)throw std::logic_error("host critical region depth underflow");
    if(--host_depth_)return;
    {std::lock_guard<std::mutex> l(mu_);if(driving_)return;}
    Poll(0);
  }
  void Poll(uint64_t units=1) {
    std::unique_lock<std::mutex> l(mu_);
    if (!current_ || owner_!=current_) return;
    auto& a=actors_.at(current_);
    if(host_depth_){
      now_+=units;a.remaining=units>=a.remaining?0:a.remaining-units;return;
    }
    do {
      uint64_t step=std::min(units,a.remaining);
      const uint64_t deadline=NextDeadline();
      if(deadline!=Forever)step=std::min(step,deadline>now_?deadline-now_:0);
      now_+=step;units-=step;a.remaining-=step;
      if(a.remaining && !Due() && !a.suspended && !units)return;
      if(!a.remaining){a.remaining=quantum_;a.ticket=++sequence_;}
      owner_=0;Drive(l);cv_.notify_all();
      while(owner_!=current_){cv_.wait(l);Drive(l);}
    } while(units);
  }
  void Yield() {
    std::unique_lock<std::mutex> l(mu_);
    if (!current_ || owner_!=current_) return;
    auto& a=actors_.at(current_);
    if(host_depth_){a.remaining=0;return;}
    a.ticket=++sequence_; a.remaining=quantum_;
    owner_=0; Drive(l);
    while(owner_!=current_) {cv_.wait(l);Drive(l);}
  }
  void CreateObject(uint64_t key,ObjectKind kind,int64_t count,int64_t maximum=1,
                    uint32_t owner=0) {
    std::lock_guard<std::mutex> l(mu_);
    objects_[key]=Object{kind,count,maximum,owner,1,false,++object_sequence_};
  }
  bool HasObject(uint64_t key) const {std::lock_guard<std::mutex> l(mu_);return objects_.count(key)!=0;}
  uint64_t LogicalObjectId(uint64_t key) const {
    std::lock_guard<std::mutex> l(mu_);return objects_.at(key).logical;
  }
  int64_t Value(uint64_t key) const {std::lock_guard<std::mutex> l(mu_);return objects_.at(key).count;}
  int64_t Set(uint64_t key,int64_t count) {
    std::lock_guard<std::mutex> l(mu_);auto& o=objects_.at(key);auto old=o.count;
    o.count=std::min(count,o.maximum);Wake();cv_.notify_all();return old;
  }
  bool Release(uint64_t key,int64_t count,int64_t* previous=nullptr) {
    std::lock_guard<std::mutex> l(mu_);auto& o=objects_.at(key);
    if(previous)*previous=o.count;
    if(o.kind==ObjectKind::Mutant) {
      if(o.owner!=current_)return false;
      if(--o.recursion)return true;
      o.owner=0;o.count=1;
    } else {if(count<=0 || count>o.maximum-o.count)return false;o.count+=count;}
    Wake();cv_.notify_all();return true;
  }
  void Pulse(uint64_t key) {
    std::lock_guard<std::mutex> l(mu_);auto& o=objects_.at(key);
    o.count=1;Wake();o.count=0;cv_.notify_all();
  }
  uint32_t Wait(std::vector<uint64_t> keys,bool all,uint64_t duration,bool alertable) {
    if(all){auto unique=keys;std::sort(unique.begin(),unique.end());
      if(std::adjacent_find(unique.begin(),unique.end())!=unique.end())return 0xC000000D;}
    Request request;request.keys=std::move(keys);request.all=all;request.alertable=alertable;
    return Block(request,duration);
  }
  uint32_t Await(std::function<bool()> predicate,uint64_t duration=Forever) {
    Request request;request.predicate=std::move(predicate);return Block(request,duration);
  }
  void Sleep(uint64_t duration,bool alertable=false) { (void)Wait({},false,duration,alertable); }
  void Alert(uint32_t id) {
    std::lock_guard<std::mutex> l(mu_);auto it=actors_.find(id);
    if(it!=actors_.end())it->second.alert=true;
    Wake();cv_.notify_all();
  }
  void Notify() {std::lock_guard<std::mutex> l(mu_);cv_.notify_all();}
  // External bootstrap admission only: wait for an actual dispatcher park,
  // after queued native setup has drained. Never park an actor owning a token
  // or a caller retaining the native global critical region.
  void WaitForPark(uint32_t id,std::function<bool()> drained=[] {return true;}) {
    std::unique_lock<std::mutex> l(mu_);
    if(host_depth_ || (current_ && owner_==current_))
      throw std::logic_error("native bootstrap barrier under guest token or host lock");
    cv_.wait(l,[&]{
      auto it=actors_.find(id);
      if(it==actors_.end())return false;
      const auto& a=it->second;
      return a.wait && !a.wait->done && !a.ready && owner_!=id && drained();
    });
  }
  void ClearAlert(uint32_t id) {std::lock_guard<std::mutex> l(mu_);actors_.at(id).alert=false;}
  // Ordered guest values describe the callback's future effect. Native pointer
  // captures are excluded. Empty descriptors cannot certify a full state.
  uint64_t Schedule(uint64_t due,uint64_t period,std::function<void()> callback,
                    std::vector<uint64_t> semantic) {
    std::lock_guard<std::mutex> l(mu_);uint64_t id=++sequence_;
    events_.emplace(std::make_pair(due,id),Event{id,period,std::move(callback),std::move(semantic)});
    cv_.notify_all();return id;
  }
  void Cancel(uint64_t id) {
    std::lock_guard<std::mutex> l(mu_);
    for(auto it=events_.begin();it!=events_.end();) {
      if(it->second.id==id)it=events_.erase(it);else ++it;
    }
  }
  // A publication is committed at a guest boundary, ordered by a sequence allocated
  // when the request is submitted, never by native worker completion order.
  uint64_t ReservePublication(uint64_t due=Forever,std::vector<uint64_t> semantic={}) {
    std::lock_guard<std::mutex> l(mu_);
    // Default admission is the next guest instruction boundary. Callers with
    // modeled device latency supply an absolute virtual due time at submission.
    if(due==Forever)due=now_+1;
    if(due<now_)throw std::logic_error("publication reserved in the past");
    uint64_t id=++publication_sequence_;
    publications_.emplace(id,Publication{due,{},std::move(semantic)});return id;
  }
  void Publish(uint64_t id,std::function<void()> completion) {
    std::lock_guard<std::mutex> l(mu_);
    auto it=publications_.find(id);
    if(it==publications_.end() || it->second.completion || !completion)
      throw std::logic_error("invalid or duplicate publication");
    it->second.completion=std::move(completion);cv_.notify_all();
  }
 private:
  struct Request {std::vector<uint64_t> keys;bool all=false,alertable=false,done=false;
    uint64_t deadline=Forever,sequence=0;uint32_t result=Timeout;
    std::function<bool()> predicate;};
  struct Actor {unsigned cpu=0;int priority=8;bool ready=true,suspended=false,exited=false,alert=false;
    uint64_t ticket=0,remaining=256;unsigned depth=0;Request* wait=nullptr;};
  struct Object {ObjectKind kind;int64_t count,maximum;uint32_t owner;unsigned recursion;bool abandoned;uint64_t logical;};
  struct Publication {uint64_t due;std::function<void()> completion;std::vector<uint64_t> semantic;};
  struct Event {uint64_t id,period;std::function<void()> callback;std::vector<uint64_t> semantic;};
  bool Available(const Object& o,uint32_t id) const {return o.count>0 || (o.kind==ObjectKind::Mutant && o.owner==id);}
  bool Take(Request& r,uint32_t id) {
    if(r.alertable && actors_.at(id).alert){r.result=UserApc;return true;}
    if(r.predicate){if(!r.predicate())return false;r.result=0;return true;}
    if(r.keys.empty())return false;
    for(auto key:r.keys)if(!objects_.count(key))throw std::logic_error("unregistered guest wait object");
    if(r.all)for(auto key:r.keys)if(!Available(objects_.at(key),id))return false;
    r.result=0;
    for(size_t i=0;i<r.keys.size();++i) {
      auto& o=objects_.at(r.keys[i]);if(!Available(o,id))continue;
      if(o.kind==ObjectKind::Mutant){if(o.owner==id)++o.recursion;else{o.owner=id;o.recursion=1;o.count=0;}}
      else if(o.kind!=ObjectKind::ManualEvent)--o.count;
      if(o.abandoned){if(r.result<0x80)r.result=uint32_t(0x80+i);o.abandoned=false;}else if(!r.all)r.result=uint32_t(i);
      if(!r.all)return true;
    }
    return r.all;
  }
  void Wake() {
    std::vector<std::pair<uint64_t,uint32_t>> order;
    for(auto& item:actors_)if(item.second.wait && !item.second.wait->done)
      order.emplace_back(item.second.wait->sequence,item.first);
    std::sort(order.begin(),order.end());
    for(auto entry:order){auto& a=actors_.at(entry.second);auto& r=*a.wait;
      if(Take(r,entry.second)){r.done=true;a.ready=true;}
      else if(r.deadline!=Forever && now_>=r.deadline){r.result=Timeout;r.done=true;a.ready=true;}
    }
  }
  void Trace(const char* reason) const {
    static bool enabled=[]{const char* p=std::getenv("EMUCAP_XENIA_SCHED_TRACE");return p && *p && *p!='0';}();
    if(!enabled)return;
    std::fprintf(stderr,"xenia-scheduler %s now=%llu owner=%u caller=%u cpu_cursor=%u\n",
      reason,(unsigned long long)now_,owner_,current_,cpu_cursor_);
    for(const auto& [id,a]:actors_){
      std::fprintf(stderr," actor=%u cpu=%u priority=%d ready=%d suspended=%d exited=%d depth=%u budget=%llu ticket=%llu",
        id,a.cpu,a.priority,a.ready,a.suspended,a.exited,a.depth,
        (unsigned long long)a.remaining,(unsigned long long)a.ticket);
      if(a.wait)std::fprintf(stderr," wait=%s done=%d deadline=%llu result=%x sequence=%llu",
        a.wait->predicate?"predicate":"objects",a.wait->done,
        (unsigned long long)a.wait->deadline,a.wait->result,(unsigned long long)a.wait->sequence);
      std::fputc('\n',stderr);
    }
    std::fflush(stderr);
  }
  auto NextPublication() const {
    return std::min_element(publications_.begin(),publications_.end(),
      [](const auto& a,const auto& b){
        return std::make_pair(a.second.due,a.first)<std::make_pair(b.second.due,b.first);
      });
  }
  bool Due() const {
    if(!events_.empty() && events_.begin()->first.first<=now_)return true;
    if(!publications_.empty() && NextPublication()->second.due<=now_)return true;
    for(const auto& item:actors_)if(item.second.wait && !item.second.wait->done && item.second.wait->deadline<=now_)return true;
    return false;
  }
  uint64_t NextDeadline() const {
    uint64_t next=events_.empty()?Forever:events_.begin()->first.first;
    if(!publications_.empty())next=std::min(next,NextPublication()->second.due);
    for(const auto& item:actors_)if(item.second.wait && !item.second.wait->done)next=std::min(next,item.second.wait->deadline);
    return next;
  }
  void Drive(std::unique_lock<std::mutex>& l) {
    if(owner_ || driving_)return;
    driving_=true;
    struct Reset {bool& flag;~Reset(){flag=false;}} reset{driving_};
    for(;;) {
      while(!publications_.empty() && NextPublication()->second.due<=now_) {
        const uint64_t id=NextPublication()->first;
        // This is an admission barrier, not an eligibility check. No guest,
        // timeout or virtual event may pass it while native I/O is unfinished.
        cv_.wait(l,[&]{return bool(publications_.at(id).completion);});
        auto cb=std::move(publications_.at(id).completion);publications_.erase(id);
        owner_=current_;l.unlock();cb();l.lock();owner_=0;
      }
      while(!events_.empty() && events_.begin()->first.first<=now_) {
        auto key=events_.begin()->first;auto event=std::move(events_.begin()->second);events_.erase(events_.begin());
        if(event.period)events_.emplace(std::make_pair(key.first+event.period,event.id),event);
        owner_=current_;l.unlock();event.callback();l.lock();owner_=0;
      }
      Wake();
      for(unsigned offset=0;offset<6;++offset) {
        unsigned cpu=(cpu_cursor_+offset)%6;uint32_t best=0;
        for(auto& item:actors_) {auto& a=item.second;
          if(!a.ready || a.exited || a.suspended || a.cpu!=cpu)continue;
          if(!best || a.priority>actors_.at(best).priority ||
             (a.priority==actors_.at(best).priority && std::make_pair(a.ticket,item.first)<std::make_pair(actors_.at(best).ticket,best)))best=item.first;
        }
        if(best){owner_=best;cpu_cursor_=(cpu+1)%6;if(last_trace_owner_!=best){Trace("select");last_trace_owner_=best;}cv_.notify_all();return;}
      }
      uint64_t next=NextDeadline();if(next==Forever)return;
      now_=std::max(now_,next);
    }
  }
  uint32_t Block(Request& r,uint64_t duration) {
    std::unique_lock<std::mutex> l(mu_);
    if(owner_!=current_ || !owner_)throw std::logic_error("guest wait without token");
    auto& a=actors_.at(current_);r.sequence=++sequence_;
    r.deadline=duration==Forever?Forever:(duration>Forever-now_?Forever:now_+duration);
    if(Take(r,current_))return r.result;
    if(!duration)return Timeout;
    if(host_depth_)throw std::logic_error("blocking guest wait under recursive host critical region");
    a.wait=&r;a.ready=false;owner_=0;Trace("block");cv_.notify_all();
    for(;;){Drive(l);if(r.done && owner_==current_)break;cv_.wait(l);}
    a.wait=nullptr;return r.result;
  }
  mutable std::mutex mu_;std::condition_variable cv_;
  std::map<uint32_t,Actor> actors_;std::map<uint64_t,Object> objects_;
  std::map<std::pair<uint64_t,uint64_t>,Event> events_;
  std::map<uint64_t,Publication> publications_;
  bool driving_=false;
  uint64_t quantum_,now_=0,sequence_=0,publication_sequence_=0,object_sequence_=0;
  uint64_t random_state_=0,random_word_=0,random_bytes_=0;unsigned random_remaining_=0;
  uint32_t last_trace_owner_=0;
  uint32_t owner_=0;unsigned cpu_cursor_=0;
  inline static thread_local uint32_t current_=0;
  inline static thread_local unsigned host_depth_=0;
};
class ExecutionScope {
 public:
  explicit ExecutionScope(uint32_t id):id_(id),active_(Scheduler::Enabled()) {
    if(active_)Scheduler::Global().Enter(id_);
  }
  ~ExecutionScope(){if(active_ && Scheduler::Global().Owns())Scheduler::Global().Leave(id_);}
  ExecutionScope(const ExecutionScope&)=delete;
  ExecutionScope& operator=(const ExecutionScope&)=delete;
 private:uint32_t id_;bool active_;
};
} // namespace emucap_xenia
