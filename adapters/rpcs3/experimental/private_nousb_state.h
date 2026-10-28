// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
namespace emucap_rpcs3::private_nousb {
struct BindingV1 {
  const void* fxo=nullptr;
  std::uint64_t epoch=0;
  std::string generation,configuration;
  bool operator==(const BindingV1&)const=default;
};
// Identity/order bookkeeping only. Native adapter must establish the real seal,
// constructor path, named_thread finished/join, fields and retained FXO lifetime.
class BirthStateV1 {
  std::mutex mutex_;
  BindingV1 binding_;
  const void* object_=nullptr;
  std::thread::id creator_;
  unsigned stage_=0;
  bool revoked_=false;
  bool fail(std::string& error,const char* why)const{error=why;return false;}
public:
  bool seal(const BindingV1& binding,std::string& error) {
    std::lock_guard lock(mutex_);
    if(stage_||revoked_||!binding.fxo||!binding.epoch||binding.generation.empty()||binding.configuration.empty())
      return fail(error,"NoUSB birth identity/configuration missing or already sealed");
    binding_=binding;creator_=std::this_thread::get_id();stage_=1;error.clear();return true;
  }
  bool construct(const BindingV1& binding,const void* object,std::string& error) {
    std::lock_guard lock(mutex_);
    if(revoked_||stage_!=1||binding!=binding_||!object||creator_!=std::this_thread::get_id())
      return fail(error,"NoUSB constructor lacks its unique pre-birth owner");
    object_=object;stage_=2;error.clear();return true;
  }
  bool worker_returning(const void* object,std::string& error) {
    std::lock_guard lock(mutex_);
    if(revoked_||stage_!=2||!object||object!=object_||creator_==std::this_thread::get_id())
      return fail(error,"NoUSB worker entry is foreign or duplicated");
    stage_=3;error.clear();return true;
  }
  bool joined(const BindingV1& binding,const void* object,std::string& error) {
    std::lock_guard lock(mutex_);
    if(revoked_||stage_!=3||binding!=binding_||object!=object_||creator_!=std::this_thread::get_id())
      return fail(error,"NoUSB join lacks its returning actual worker");
    stage_=4;error.clear();return true;
  }
  bool current(const BindingV1& binding,const void* object,std::string& error) {
    std::lock_guard lock(mutex_);
    if(revoked_||stage_!=4||binding!=binding_||!object||object!=object_)
      return fail(error,"NoUSB retained birth epoch/identity/configuration is unavailable");
    error.clear();return true;
  }
  bool retire(const void* object,std::string& error) {
    std::lock_guard lock(mutex_);
    const bool valid=!revoked_&&stage_==4&&object&&object==object_;
    revoked_=true;
    if(!valid)return fail(error,"NoUSB retirement is foreign, incomplete or duplicated");
    error.clear();return true;
  }
  void revoke(){std::lock_guard lock(mutex_);revoked_=true;}
};
}
