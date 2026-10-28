// Retained input companion; InputRead supplies the actual physical reader.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <atomic>
#include <functional>
#include <string>
#include <thread>
namespace emucap_rpcs3::native_root {
template<class InputRead,class Observation> class InputPublication {
  InputRead& input_;
  const std::function<bool(std::string&)> physical_;
  Observation expected_{};
  bool initialized_=false;
  std::atomic<bool> revoked_{false};
  const std::thread::id owner_=std::this_thread::get_id();
  bool reject(std::string& error,const char* why){revoked_=true;error=why;return false;}
public:
  InputPublication(InputRead& input,std::function<bool(std::string&)> physical)
    :input_(input),physical_(std::move(physical)){}
  bool acquire(std::string& error){
    if(owner_!=std::this_thread::get_id()||initialized_||revoked_)
      return reject(error,"MCP publication acquisition is owner-only/single-use");
    if(!input_.publish(&expected_,error)){revoked_=true;return false;}
    initialized_=true;return actual(error);
  }
  bool actual(std::string& error){
    // Thread check precedes the first borrowed reader/Partial access.
    if(owner_!=std::this_thread::get_id()||!initialized_||revoked_)
      return reject(error,"MCP publication belongs to a revoked/foreign owner");
    if(!input_.actual(error)){revoked_=true;return false;}
    bool physical=false;
#if defined(__cpp_exceptions)
    try {
#endif
      if(physical_)physical=physical_(error);
#if defined(__cpp_exceptions)
    }catch(...) {
      (void)input_.actual(error);return reject(error,"MCP physical publication check threw");
    }
#endif
    const bool retained=input_.actual(error);
    if(!physical||!retained){revoked_=true;return false;}
    Observation current{};
    if(!input_.publish(&current,error)){revoked_=true;return false;}
    const auto& a=current.origin;const auto& b=expected_.origin;
    if(current.complete!=expected_.complete||a.generation!=b.generation||a.serial!=b.serial||
       a.reader!=b.reader||a.idm_lock!=b.idm_lock)
      return reject(error,"MCP publication changed its exact completed capture");
    return true;
  }
  template<class Status> bool bound(const Status& status,std::string& error){
    if(!actual(error))return false;
    // Disabled InputRead publishes an empty observation and grants no receipt.
    if(!expected_.complete)return expected_.origin.generation==0&&expected_.origin.serial==0;
    if(!expected_.origin.reader||!expected_.origin.idm_lock||
       status.generation!=expected_.origin.generation||status.capture_serial!=expected_.origin.serial)
      return reject(error,"MCP publication belongs to a different Root capture");
    return actual(error);
  }
  template<class Callback> bool check(Callback callback,std::string& error){
    if(!actual(error))return false;
    const bool accepted=input_.check(callback,error);
    // POST even false/throw: InputRead.check catches verifier exceptions and
    // performs its own actual check. Recheck this envelope before returning.
    const bool retained=actual(error);
    return accepted&&retained;
  }
};
}
