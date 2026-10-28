// Birth metadata only. Native authority additionally requires the concrete
// creator storage provider, physical FXO Reader and actual owner TLS/phase.
#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
namespace emucap_rpcs3::cold_state {
class Birth {
public:
  struct Identity {
    const void* container=nullptr;const void* renderer=nullptr;uint64_t birth=0;
    std::thread::id owner;
    bool operator==(const Identity&)const=default;
  };
private:
  std::mutex mutex_;Identity identity_;bool begun_=false,dead_=false,created_=false;
  bool first_=false,second_=false,complete_=false,owner_live_=false;
  static bool fail(std::string& e,const char* s){e=s;return false;}
public:
  class Creator {
    friend class Birth;Birth* birth_=nullptr;std::thread::id thread_=std::this_thread::get_id();bool completed_=false;
    explicit Creator(Birth& b):birth_(&b){}
  public:
    Creator(Creator&& o)noexcept:birth_(std::exchange(o.birth_,nullptr)),thread_(o.thread_),completed_(o.completed_){}
    Creator(const Creator&)=delete;Creator& operator=(const Creator&)=delete;
    ~Creator(){if(birth_&&!completed_){std::lock_guard lock(birth_->mutex_);birth_->dead_=true;}}
    bool created(const void* renderer,std::string& e){
      if(thread_!=std::this_thread::get_id())return fail(e,"foreign creator");
      std::lock_guard lock(birth_->mutex_);
      if(!renderer||birth_->created_||birth_->dead_)return fail(e,"duplicate/unknown created renderer");
      birth_->identity_.renderer=renderer;birth_->created_=true;return true;
    }
    bool first_drain(std::string& e){
      if(thread_!=std::this_thread::get_id())return fail(e,"foreign first drain");
      std::lock_guard lock(birth_->mutex_);if(birth_->first_||birth_->dead_)return fail(e,"invalid first callback drain");birth_->first_=true;return true;
    }
    bool second_drain(std::string& e){
      if(thread_!=std::this_thread::get_id())return fail(e,"foreign second drain");
      std::lock_guard lock(birth_->mutex_);if(!birth_->first_||birth_->second_||birth_->dead_)return fail(e,"invalid second callback drain");birth_->second_=true;return true;
    }
    bool complete(std::string& e){
      if(thread_!=std::this_thread::get_id())return fail(e,"foreign creator completion");
      std::lock_guard lock(birth_->mutex_);
      if(completed_||!birth_->created_||!birth_->first_||!birth_->second_||birth_->dead_)return fail(e,"creator/callback drains incomplete");
      birth_->complete_=true;completed_=true;return true;
    }
  };
  class Owner {
    friend class Birth;Birth* birth_=nullptr;std::thread::id thread_=std::this_thread::get_id();
    explicit Owner(Birth& b):birth_(&b){}
  public:
    Owner(Owner&& o)noexcept:birth_(std::exchange(o.birth_,nullptr)),thread_(o.thread_){}
    Owner(const Owner&)=delete;Owner& operator=(const Owner&)=delete;
    ~Owner(){if(birth_){std::string e;if(!leave(e))std::terminate();}}
    bool leave(std::string& e){
      if(!birth_||thread_!=std::this_thread::get_id())return fail(e,"foreign/empty cold owner release");
      std::lock_guard lock(birth_->mutex_);birth_->owner_live_=false;birth_->dead_=true;birth_=nullptr;return true;
    }
  };
  explicit Birth(const void* container){identity_.container=container;}
  std::optional<Creator> begin(bool restore,std::string& e){
    std::lock_guard lock(mutex_);if(restore||begun_||!identity_.container){e="cold birth restore/duplicate/unknown container";return {};}
    begun_=true;identity_.birth=1;return Creator(*this);
  }
  std::optional<Owner> owner_enter(const void* renderer,std::string& e){
    std::lock_guard lock(mutex_);if(!created_||owner_live_||dead_||identity_.renderer!=renderer){e="unknown/duplicate cold owner";return {};}
    owner_live_=true;identity_.owner=std::this_thread::get_id();return Owner(*this);
  }
  bool ready(std::string& e){std::lock_guard lock(mutex_);if(!complete_||!owner_live_||dead_){e="actual cold creator/owner not complete";return false;}return true;}
  std::optional<Identity> snapshot(){std::string e;if(!ready(e))return {};std::lock_guard lock(mutex_);if(dead_||!owner_live_)return {};return identity_;}
  bool check(const Identity& expected,std::string& e){std::lock_guard lock(mutex_);return (complete_&&owner_live_&&!dead_&&identity_==expected)||fail(e,"cold birth/owner identity changed");}
};
}
