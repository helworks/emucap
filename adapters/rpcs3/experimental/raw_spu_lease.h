// Retained class lease for the existing raw_spu_cleanup projection only.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifndef EMUCAP_RPCS3_RAW_SPU_LEASE_V1_H
#define EMUCAP_RPCS3_RAW_SPU_LEASE_V1_H
#include "emucap_rpcs3_lifecycle_state.h"
#include <array>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

class reader_lock;
namespace emucap_rpcs3::native_fxo_lifetime {class Reader;}
namespace emucap_rpcs3::native_root {template<class Reader,class IdmLock> class IdentityCut;}
namespace emucap_rpcs3::raw_spu_lease {
using Origin=lifecycle_state::Origin;
using VerifyCut=lifecycle_state::VerifyCut;
struct Snapshot {
  std::uint32_t count=0;
  std::array<std::uint32_t,5> ids{};
  bool operator==(const Snapshot&)const=default;
};
namespace detail {
class MutexHold {
public:
  virtual ~MutexHold()=default;
  virtual bool held_here()const=0;
};
template<class Mutex> class TypedMutexHold final:public MutexHold {
  const std::thread::id owner_=std::this_thread::get_id();
  std::unique_lock<Mutex> lock_;
public:
  explicit TypedMutexHold(Mutex& mutex):lock_(mutex,std::try_to_lock){}
  ~TypedMutexHold()override {
    // Native mutexes must never be unlocked by a cancellation/foreign thread.
    if(owner_!=std::this_thread::get_id())std::terminate();
  }
  bool held_here()const override{return owner_==std::this_thread::get_id()&&lock_.owns_lock();}
};
template<class Mutex> std::unique_ptr<MutexHold> try_mutex(Mutex& mutex,std::string& error) {
  auto held=std::make_unique<TypedMutexHold<Mutex>>(mutex);
  if(!held->held_here()){error="raw-SPU limits mutex is busy; no blocking acquisition under IDM";return {};}
  return held;
}
// Only the Native implementation binds these readers. This engine is also
// instantiated by focused fixtures with real locks/Gate. No generic bool grants
// admission: absence of ANY endpoint leaves the class unsupported.
struct Access {
  VerifyCut actual;
  std::function<bool(std::string&)> no_restore;
  std::function<std::unique_ptr<MutexHold>(std::string&)> try_lock;
  std::function<bool(std::string&)> no_raw_actors;
  std::function<bool(Snapshot&,std::string&)> read_globals;
};
class Admission;
}
class RawClassLease {
  friend class detail::Admission;
  Origin expected_{};
  VerifyCut verify_;
  detail::Access access_;
  std::unique_ptr<detail::MutexHold> mutex_;
  std::thread::id owner_;
  bool revoked_=false;
  bool reject(std::string& error,const char* reason){revoked_=true;error=reason;return false;}
  bool actual(const Origin& requested,std::string& error) {
    if(requested!=expected_||!expected_.generation||!expected_.serial||!expected_.reader||!expected_.idm_lock)
      return reject(error,"raw-SPU class capture origin is stale or foreign");
    if(!access_.actual||!access_.actual(expected_,error)){
      revoked_=true;if(error.empty())error="raw-SPU actual cut revoked";return false;
    }
    return true;
  }
public:
  RawClassLease()=default;
  ~RawClassLease()=default;
  RawClassLease(const RawClassLease&)=delete;
  RawClassLease& operator=(const RawClassLease&)=delete;
  RawClassLease(RawClassLease&&)=delete;
  RawClassLease& operator=(RawClassLease&&)=delete;
  bool engaged()const{return mutex_!=nullptr;}
  // Retain this LOCAL object through Root serialization/publication and its
  // FINAL retained check. check() never releases the class lock, even on revoke.
  // The borrowed FXO Reader and same actual IDM lock must outlive this object.
  bool check(const Origin& requested,std::string& error) {
    if(owner_!=std::this_thread::get_id()){
      error="raw-SPU class lease accessed from foreign thread";return false;
    }
    if(revoked_) {error="raw-SPU class lease was revoked";return false;}
#if defined(__cpp_exceptions)
    try {
#endif
      if(!actual(requested,error))return false;
      const bool verified=verify_&&verify_(expected_,error);
      // Mandatory direct cut/Reader check AFTER every caller callback, including
      // FINAL. A callback returning true cannot conceal its own revocation.
      if(!actual(requested,error))return false;
      if(!verified)return reject(error,"raw-SPU retained capture verifier rejected");
      const bool no_restore=access_.no_restore&&access_.no_restore(error);
      if(!actual(requested,error))return false;
      if(!no_restore){revoked_=true;if(error.empty())error="raw-SPU NoRestore proof unavailable";return false;}
      error.clear();return true;
#if defined(__cpp_exceptions)
    }catch(...){return reject(error,"raw-SPU retained capture verifier threw");}
#endif
  }
  bool snapshot(const Origin& requested,Snapshot& output,std::string& error) {
    if(!check(requested,error))return false;
    if(!mutex_||!mutex_->held_here())return reject(error,"raw-SPU class has no retained native mutex");
    Snapshot observed;
    bool read=false;
#if defined(__cpp_exceptions)
    try {
#endif
      read=access_.read_globals&&access_.read_globals(observed,error);
#if defined(__cpp_exceptions)
    }catch(...){return reject(error,"raw-SPU typed reader threw");}
#endif
    if(!check(requested,error))return false;
    if(!read)return reject(error,"raw-SPU typed reader failed");
    if(observed.count)return reject(error,"unsupported nonzero raw-SPU counter despite actor-free class lease");
    for(auto id:observed.ids)if(id)return reject(error,"unsupported nonempty raw-SPU slot despite actor-free class lease");
    output=observed;error.clear();return true;
  }
};
namespace detail {
class Admission {
public:
  static bool run(const Origin& origin,VerifyCut verify,Access access,RawClassLease& output,std::string& error) {
    if(output.engaged()){error="raw-SPU class lease output already retains an observation";return false;}
    RawClassLease candidate;
    candidate.owner_=std::this_thread::get_id();candidate.expected_=origin;
    candidate.verify_=std::move(verify);candidate.access_=std::move(access);
    if(!candidate.check(origin,error))return false;
    if(!candidate.access_.try_lock||!candidate.access_.no_raw_actors||!candidate.access_.read_globals){
      error="raw-SPU native class endpoint unavailable";return false;
    }
#if defined(__cpp_exceptions)
    try {
#endif
      candidate.mutex_=candidate.access_.try_lock(error);
      if(!candidate.check(origin,error))return false;
      if(!candidate.mutex_||!candidate.mutex_->held_here()){
        if(error.empty())error="raw-SPU limits mutex unavailable";
        return false;
      }
      const bool no_actors=candidate.access_.no_raw_actors(error);
      if(!candidate.check(origin,error))return false;
      if(!no_actors){if(error.empty())error="raw-SPU native actor ownership unknown";return false;}
#if defined(__cpp_exceptions)
    }catch(...){error="raw-SPU class admission endpoint threw";return false;}
#endif
    output.owner_=candidate.owner_;output.expected_=candidate.expected_;
    output.verify_=std::move(candidate.verify_);output.access_=std::move(candidate.access_);
    output.mutex_=std::move(candidate.mutex_);output.revoked_=false;
    error.clear();return true;
  }
};
inline bool admit(const Origin& origin,VerifyCut verify,Access access,RawClassLease& output,std::string& error){
  return Admission::run(origin,std::move(verify),std::move(access),output,error);
}
// Defined in the actual sys_spu.cpp overlay, using the actual spu_limits_t.
std::unique_ptr<MutexHold> try_lock_limits_v1(std::string& error);
// Same actual TU as BOTH standalone loaders, whose complete out-of-line bodies
// must be enrolled before the class can rely on the FXO Reader for these writes.
bool loader_entries_enrolled_v1();
}
// Caller supplies the SAME retained Native FXO/IDM cut used by its observation.
// verify must preserve the complete immutable capture envelope (generation,
// serial, origin and mode); the Native adapter independently checks physical
// Reader/IDM identity, actual pause/renderer hold, sealed profile and NoRestore.
bool try_hold_raw_class(const native_root::IdentityCut<native_fxo_lifetime::Reader,::reader_lock>&,
    const Origin&,const VerifyCut&,RawClassLease&,std::string&);
}
#endif
