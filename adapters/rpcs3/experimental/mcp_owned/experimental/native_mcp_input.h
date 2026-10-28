// Native adapter: every mutating operation receives an actual held boundary.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifndef EMUCAP_RPCS3_NATIVE_MCP_INPUT_V1_H
#define EMUCAP_RPCS3_NATIVE_MCP_INPUT_V1_H
#include "mcp_transaction.h"
#include "native_boundary.h"
#include "native_input_profile.h"
#include "Emu/emucap/emucap_rpcs3.h"
#include <optional>

namespace emucap_rpcs3::native_input_profile {
bool requested();
bool verify_mcp_profile_v1(std::string&);
}
namespace emucap_rpcs3::native_mcp_input {
inline bool requested(){return native_input_profile::requested();}
inline bool profile_current(std::string& error){return native_input_profile::verify_mcp_profile_v1(error);}
inline bool starting(emucap_producer::InputTarget target,std::string& error){
  return !requested()||mcp::gate().starting(target,{&g_emucap_pad_active,&g_emucap_pad_digital1,&g_emucap_pad_digital2},error);
}
inline bool activate(native_boundary::Frozen& boundary,emucap_producer::InputTarget target,std::string& error){
  if(!requested())return true;
  {mcp::Gate::Reader existing;if(mcp::gate().read(existing,error))
    return existing.check(error)&&mcp::same(existing.target(),target)&&boundary.check(error)&&existing.check(error);}
  return mcp::gate().activate(boundary,target,error);
}
inline bool close(std::string& error){return !requested()||mcp::gate().close(error);}
inline std::shared_ptr<mcp::Gate::Publication> live(native_boundary::Frozen& boundary,const emucap_producer::InputRequest& request,
                 const emucap_producer::InputCommit& context,uint64_t frame,
                 std::string& error){
  if(!requested()){error="MCP transaction adapter requires selected private input";return {};}
  auto publication=std::make_shared<mcp::Gate::Publication>(); // all allocation BEFORE effects
  if(!mcp::gate().enter(boundary,publication->writer,error)||
     !mcp::gate().live_retained(publication->writer,request,context,frame,
                              publication->common,publication->receipt,error))return {};
  return publication;
}
inline bool read_tuple(mcp::Tuple& result,std::string& error,const mcp::ReadBorrow* borrowed=nullptr){
  if(borrowed)return mcp::gate().snapshot(*borrowed,result,error);
  return mcp::gate().consume(result,error);
}
// Input-only lease. No Pad/IDM/config lock is acquired or reentered here.
// EMUCAP_MCP_CAPTURE_READ_BEGIN -- standalone source-extracted focal fixture.
class CaptureRead {
  enum class Stage { collecting, complete };
  std::optional<mcp::Gate::Reader> owned_;
  mcp::ReadBorrow borrow_;
  bool initialized_=false,enabled_=false,has_borrow_=false,expected_exact_=false;
  mutable std::atomic<bool> rejected_{false};
  std::thread::id owner_;
  uint64_t generation_=0;
  Stage stage_=Stage::collecting;
  mcp::Observation result_;
  const void* partial_=nullptr;
  bool(*origin_actual_)(const void*,const mcp::Origin&,bool,bool)=nullptr;
  bool reject(std::string& error,const char* why)const {
    rejected_=true;error=why;return false;
  }
  bool lease_actual(std::string& error)const {
    // In particular, do NOT dereference partial_ or a borrowed owner frame on
    // a foreign thread. The lease validation itself may read that frame.
    if(!initialized_||owner_!=std::this_thread::get_id())
      return reject(error,"MCP capture belongs to a different or missing owner frame");
    if(rejected_){error="MCP capture already rejected";return false;}
    if(!enabled_)return true;
    if(has_borrow_?!borrow_.check(error):(!owned_||!owned_->check(error))){rejected_=true;return false;}
    return true;
  }
public:
  bool begin(uint64_t generation,const mcp::ReadBorrow* borrowed,std::string& error){
    if(initialized_)return reject(error,"MCP capture begin is single use");
    initialized_=true;owner_=std::this_thread::get_id();
    enabled_=requested();generation_=generation;if(!enabled_)return true;
    if(!generation)return reject(error,"MCP capture requires current source generation");
    if(borrowed){
      borrow_=*borrowed;has_borrow_=true;
      if(!lease_actual(error)||!borrow_.stamp()||borrow_.stamp()->generation!=generation)
        return reject(error,"MCP capture borrow has a different generation");
      if(!mcp::gate().snapshot(borrow_,result_.tuple,error)){rejected_=true;return false;}
      return lease_actual(error);
    }
    owned_.emplace();if(!mcp::gate().read(*owned_,error)){rejected_=true;return false;}
    result_.tuple=owned_->snapshot();return lease_actual(error);
  }
  template<class Partial> bool bind(const Partial& source,std::string& error){
    if(!lease_actual(error))return false; // BEFORE the first source access.
    if(!enabled_)return true;
    if(partial_||stage_!=Stage::collecting)return reject(error,"MCP capture bind is single use");
    const auto& origin=source.identity_origin;
    if(source.capture_generation!=generation_||!source.capture_serial||origin.generation!=generation_||
       origin.serial!=source.capture_serial||!origin.reader||!origin.idm_lock||source.capture_complete)
      return reject(error,"MCP capture lacks a collecting actual source origin");
    expected_exact_=source.exact_identity_complete;
    result_.origin={origin.generation,origin.serial,origin.reader,origin.idm_lock};partial_=&source;
    origin_actual_=[](const void* p,const mcp::Origin& expected,bool complete,bool exact){
      const auto& s=*static_cast<const Partial*>(p);const auto& o=s.identity_origin;
      return s.capture_generation==expected.generation&&s.capture_serial==expected.serial&&
        o.generation==expected.generation&&o.serial==expected.serial&&o.reader==expected.reader&&
        o.idm_lock==expected.idm_lock&&s.capture_complete==complete&&s.exact_identity_complete==exact;
    };
    return actual(error);
  }
  bool actual(std::string& error)const{
    if(!lease_actual(error))return false;
    if(!enabled_)return true;
    if(partial_&&(!origin_actual_||!origin_actual_(partial_,result_.origin,stage_==Stage::complete,expected_exact_)))
      return reject(error,"MCP exact collecting/complete/identity origin revoked");
    return true;
  }
  template<class Check> bool check(Check callback,std::string& error)const {
    // Copy the callable before PRE; no caller can replace it between checks.
    if(!actual(error))return false;
    bool accepted=false;
#if defined(__cpp_exceptions)
    try {
#endif
      accepted=callback();
#if defined(__cpp_exceptions)
    }catch(...) {
      (void)actual(error);return reject(error,"MCP retained callback threw");
    }
#endif
    const bool held=actual(error); // POST even after callback returned false.
    if(!accepted)return reject(error,"MCP retained callback rejected");
    return held;
  }
  // Owner-only completion, immediately AFTER the actual collector's guarded
  // source assignment (or RawFrame.complete). NO callback may intervene. The
  // source owner must run actual() BEFORE assigning capture_complete, including
  // in a build without RawFrame. This method neither mutates Partial nor makes
  // a weakened complete envelope visible to any callback.
  bool owner_completed(std::string& error){
    if(!lease_actual(error))return false;
    if(!enabled_)return true;
    if(stage_!=Stage::collecting||!partial_||!origin_actual_||
       !origin_actual_(partial_,result_.origin,true,expected_exact_))
      return reject(error,"MCP owner completion changed its exact retained source");
    stage_=Stage::complete;result_.complete=true;return actual(error);
  }
  bool publish(mcp::Observation* output,std::string& error)const{
    if(output)*output={};
    if(!actual(error))return false;
    if(enabled_&&stage_!=Stage::complete)return reject(error,"MCP observation still collecting");
    if(output)*output=result_;
    return true;
  }
};
// EMUCAP_MCP_CAPTURE_READ_END
}
#endif
