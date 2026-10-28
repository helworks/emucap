// Owner-local diagnostic envelope. Native instantiation MUST use the actual
// ClassLeaseV1, IdentityCut and renderer Guard; no generic boolean admits USB.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <utility>
namespace emucap_rpcs3::nousb_publication {
template<class Cut,class Source,class Lease,class Receipt> class Publication {
  const Cut& cut_;
  const Source& source_;
  const decltype(std::declval<Source>().identity_origin) origin_;
  const uint64_t generation_,serial_;
  const bool exact_,complete_;
  const std::thread::id owner_=std::this_thread::get_id();
  const std::function<bool()> frozen_;
  const std::function<bool(std::string&)> physical_;
  // Lease dies BEFORE borrowed cut/source and on the same thread as acquire.
  Lease lease_;
  Receipt receipt_{};
  std::atomic<bool> revoked_{false};
  bool attempted_=false,captured_=false;
  std::string reason_;
  bool reject(std::string& error,const char* why){revoked_=true;error=why;return false;}
  bool same(std::string& error){
    if(owner_!=std::this_thread::get_id())return reject(error,"NoUSB publication belongs to another owner");
    if(revoked_)return reject(error,"NoUSB publication is revoked");
    const auto& o=source_.identity_origin;
    if(!generation_||!serial_||!exact_||!complete_||
       origin_.generation!=generation_||origin_.serial!=serial_||!origin_.reader||!origin_.idm_lock||
       source_.capture_generation!=generation_||source_.capture_serial!=serial_||
       source_.capture_complete!=complete_||source_.exact_identity_complete!=exact_||
       o.generation!=origin_.generation||o.serial!=origin_.serial||
       o.reader!=origin_.reader||o.idm_lock!=origin_.idm_lock)
      return reject(error,"NoUSB publication changed its exact completed capture");
    if(!cut_.actual(origin_,error)){revoked_=true;return false;}
    return true;
  }
  bool snapshot_current(std::string& error){
    if(!actual(error))return false;
    bool accepted=false;
#if defined(__cpp_exceptions)
    try {
#endif
      if(frozen_)accepted=frozen_();
#if defined(__cpp_exceptions)
    }catch(...){(void)actual(error);return reject(error,"NoUSB frozen verifier threw");}
#endif
    const bool retained=actual(error); // POST also on false and FINAL true.
    if(!accepted&&retained)return reject(error,"NoUSB frozen verifier rejected");
    return accepted&&retained;
  }
public:
  Publication(const Cut& cut,const Source& source,std::function<bool()> frozen,
      std::function<bool(std::string&)> physical)
    :cut_(cut),source_(source),origin_(source.identity_origin),
     generation_(source.capture_generation),serial_(source.capture_serial),
     exact_(source.exact_identity_complete),complete_(source.capture_complete),
     frozen_(std::move(frozen)),physical_(std::move(physical)){}
  Publication(const Publication&)=delete;Publication&operator=(const Publication&)=delete;
  Publication(Publication&&)=delete;Publication&operator=(Publication&&)=delete;
  bool actual(std::string& error){
    // This validates the common physical envelope, not the Native class itself.
    // ClassLease.check below is mandatory before publication when captured.
    if(!same(error))return false;
    bool physical=false;
#if defined(__cpp_exceptions)
    try {
#endif
      if(physical_)physical=physical_(error);
#if defined(__cpp_exceptions)
    }catch(...){(void)same(error);return reject(error,"NoUSB direct physical check threw");}
#endif
    const bool retained=same(error);
    if(!physical&&retained)return reject(error,"NoUSB actual physical boundary revoked");
    return physical&&retained;
  }
  template<class Acquire> bool acquire(Acquire acquire_native,std::string& error){
    if(!actual(error))return false;
    if(attempted_)return reject(error,"NoUSB publication acquisition is single-use");
    attempted_=true;
    const auto current=[&]{return snapshot_current(reason_);};
    Receipt candidate;
    captured_=acquire_native(cut_,origin_,current,lease_,reason_)&&lease_.snapshot(candidate,reason_);
    if(!actual(error))return false;
    if(captured_){
      if(candidate.generation!=generation_||candidate.serial!=serial_||!candidate.birth_epoch||
         !candidate.resources_not_started||!candidate.worker_finished||!candidate.joined||candidate.words.empty())
        return reject(error,"NoUSB class provider returned a foreign/incomplete receipt");
      receipt_=std::move(candidate);reason_.clear();
    }else{
      receipt_={};if(reason_.empty())reason_="NoUSB class lease unavailable";
    }
    // Busy/unknown has no typed payload; it never substitutes an empty capture.
    return actual(error);
  }
  template<class Status> bool bound(const Status& status,std::string& error){
    if(!actual(error))return false;
    if(status.generation!=generation_||status.capture_serial!=serial_)
      return reject(error,"NoUSB publication belongs to another Root capture");
    return true;
  }
  template<class Callback,class Status> bool check(Callback callback,const Status& status,std::string& error){
    if(!attempted_||!bound(status,error))return false;
    bool accepted=false;
#if defined(__cpp_exceptions)
    try {
#endif
      accepted=callback();
#if defined(__cpp_exceptions)
    }catch(...){(void)bound(status,error);return reject(error,"NoUSB sibling verifier threw");}
#endif
    const bool retained=bound(status,error);
    if(!accepted||!retained){revoked_=true;return false;}
    // The actual Native class verifier is LAST; its snapshotCurrent fences
    // every arbitrary callback against this same cut/direct guard/Partial.
    const bool held=captured_?lease_.check(error):snapshot_current(error);
    const bool final=bound(status,error);
    if(!held||!final){revoked_=true;return false;}
    return true;
  }
  bool captured()const{return captured_;}
  const Receipt* receipt()const{return captured_?&receipt_:nullptr;}
  const std::string& reason()const{return reason_;}
  uint64_t generation()const{return generation_;}
  uint64_t serial()const{return serial_;}
};
}
