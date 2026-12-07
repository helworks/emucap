// Native Root coverage diagnostics; unknown contracts never publish witnesses.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <thread>
#include "native_observe.h"
#include "class_collection.h"
namespace emucap_rpcs3::native_class_collection {class Frames;}
#include "native_fxo_lifetime.h"
#include "emucap_rpcs3_diagnostic_identity.h"
class reader_lock;
namespace emucap_rpcs3::native_lifecycle {template<class Cut> class RawFrame;}
namespace emucap_rpcs3::sysio_native {class Publication;}
namespace emucap_rpcs3::native_mcp_input {class CaptureRead;}
namespace emucap_rpcs3::private_nousb {class Publication;}
namespace emucap_rpcs3::nowd_publication {class Companion;}
namespace emucap_rpcs3::native_root {
// Serialize completely before the FINAL retained check. The publisher receives
// owned bytes only AFTER that callback and its immediate actual post-check.
// No caller callback runs after commit; the outer local frame retains locks.
template<class Held,class Serialize,class Publish> bool publish_retained(
    Held&& held,Serialize&& serialize,Publish&& publish,std::string& error) {
#if defined(__cpp_exceptions)
  try {
#endif
    if(!held(error))return false;
    auto bytes=serialize();
    if(!held(error))return false; // FINAL, POSTserialize and BEFORE publication
    return publish(bytes,error);
#if defined(__cpp_exceptions)
  }catch(...) {error="Root serialization/publication failed";return false;}
#endif
}
// The Native instantiation binds the actual non-unlockable reader_lock and
// locally retained FXO Reader; neither object may outlive this stack frame.
template<class Reader,class IdmLock> class IdentityCut {
  const Reader* reader_;
  const IdmLock* idm_;
  uint64_t generation_,serial_;
  std::thread::id owner_=std::this_thread::get_id();
public:
  IdentityCut(uint64_t generation,uint64_t serial,const Reader& reader,const IdmLock& idm)
    :reader_(&reader),idm_(&idm),generation_(generation),serial_(serial){}
  IdentityCut(const IdentityCut&)=delete;
  IdentityCut& operator=(const IdentityCut&)=delete;
  observe::IdentityOrigin origin() const {return {generation_,serial_,reader_,idm_};}
  bool actual(const observe::IdentityOrigin& origin,std::string& error) const {
    if(!generation_||!serial_||owner_!=std::this_thread::get_id()||
       origin.generation!=generation_||origin.serial!=serial_||
       origin.reader!=reader_||origin.idm_lock!=idm_||!reader_->valid()) {
      error="exact diagnostic capture origin/Reader/IDM cut is stale or foreign";return false;
    }
    return true;
  }
  bool check(const observe::IdentityOrigin& origin,const std::function<bool()>& frozen,
             std::string& error) const {
    if(!actual(origin,error))return false;
    bool accepted=false;
#if defined(__cpp_exceptions)
    try {
#endif
      if(frozen)accepted=frozen();
#if defined(__cpp_exceptions)
    }catch(...){(void)actual(origin,error);error="exact diagnostic verifier threw";return false;}
#endif
    const bool retained=actual(origin,error);
    if(!accepted&&retained)error="exact diagnostic frozen verifier rejected";
    return retained&&accepted;
  }
};
using NativeIdentityCut=IdentityCut<native_fxo_lifetime::Reader,::reader_lock>;
template<class Cut> bool validate_exact_origin(uint64_t generation,const observe::Partial& captured,
    const Cut& cut,std::string& error) {
  if(!captured.capture_complete||!captured.exact_identity_complete||
     captured.capture_generation!=generation||!captured.capture_serial||
     captured.identity_origin.generation!=captured.capture_generation||
     captured.identity_origin.serial!=captured.capture_serial) {
    error="exact diagnostic capture provenance incomplete or stale";return false;
  }
  return cut.actual(captured.identity_origin,error);
}
template<class Cut> bool identify_at_cut(std::span<const diagnostic_identity::Entry> entries,
    const Cut& cut,const observe::IdentityOrigin& origin,const std::function<bool()>& frozen,
    diagnostic_identity::Identification& output,std::string& error) {
  return diagnostic_identity::identify_guarded(entries,[&](std::string& why) {
    return cut.check(origin,frozen,why);
  },output,error);
}
struct Family {
  std::string name, category, reason,raw_name;
  uint64_t generation=0, words=0;
  uint64_t raw_index=0;
  bool typed_capture=false;
  bool canonical_eligible=false; // Contextual class eligibility, never global admission.
  bool operator==(const Family&) const=default;
};
struct Status {
  uint64_t generation=0, capture_serial=0, raw_count=0, typed_count=0;
  bool attempted=false, admitted=false;
  bool exact_identity_diagnostics=false;
  std::vector<Family> families;
  std::vector<class_collection::Payload> collected_payloads;
  std::vector<lifecycle_state::FamilyCapture> lifecycle_status;
  std::vector<std::string> missing_contracts;
  std::vector<std::string> verified_provenance_negatives;
  std::string admission_error;
  bool operator==(const Status&) const=default;
};
// Actual production guard used by write_trace; dependent types allow a real
// RawFrame/Gate fixture without importing Native CPU/renderer definitions.
template<class RawFrame,class Companion> bool bound_diagnostic_publication(
    const Status& status,RawFrame* raw,Companion* companion,std::string& error) {
  const auto same=[&] {
    // Direct owner/physical check before accessing any borrowed frame members.
    if(raw&&!raw->actual(error))return false;
    bool has_raw=false;
    for(const auto& family:status.lifecycle_status)
      if(family.family==lifecycle_state::Family::raw_spu_cleanup&&
         family.outcome!=lifecycle_state::Outcome::unsupported)has_raw=true;
    if(has_raw&&(!raw||!raw->raw().engaged())) {
      error="Raw Root publication lost its class hold";return false;
    }
    if(companion&&!companion->bound(status,error))return false;
    if(raw) {
      const auto origin=raw->origin();const auto& lifecycle=raw->lifecycle();
      if(origin.generation!=status.generation||origin.serial!=status.capture_serial||
         (lifecycle?lifecycle->families!=status.lifecycle_status:!status.lifecycle_status.empty())) {
        error="Raw Root publication is foreign or changed";return false;
      }
    }
    return true;
  };
  return same();
}
template<class RawFrame,class Companion> bool retain_diagnostic_publication(
    const Status& status,RawFrame* raw,Companion* companion,std::string& error) {
  if(!bound_diagnostic_publication(status,raw,companion,error))return false;
  if(companion) {
    if(!companion->check(error,raw))return false;
  } else if(raw&&!raw->check(error))return false;
  return bound_diagnostic_publication(status,raw,companion,error);
}
template<class RawFrame,class Companion,class Input> bool retain_diagnostic_publication(
    const Status& status,RawFrame* raw,Companion* companion,Input* input,std::string& error) {
  const auto actual=[&] {
    return (!input||input->bound(status,error))&&
      bound_diagnostic_publication(status,raw,companion,error);
  };
  if(!actual())return false;
  const auto verify=[&]{return retain_diagnostic_publication(status,raw,companion,error);};
  const bool accepted=input?input->check(verify,error):verify();
  const bool retained=actual(); // POST every verifier, even false/throw.
  return accepted&&retained;
}

// Observes the existing same-generation projection results, not Native objects.
// NoUSB is an additional diagnostic hold, never a typed policy proof. The FULL
// Raw/Sysio/Input relation is checked AFTER its last arbitrary callback too.
template<class Raw,class Sysio,class Input,class NoUSB> bool retain_nousb_diagnostic_publication(
    const Status& status,Raw* raw,Sysio* sysio,Input* input,NoUSB* usb,std::string& error){
  const auto actual=[&]{return (!usb||usb->bound(status,error))&&(!input||input->bound(status,error))&&
    bound_diagnostic_publication(status,raw,sysio,error);};
  if(!actual())return false;
  const auto others=[&]{return retain_diagnostic_publication(status,raw,sysio,input,error);};
  const bool accepted=usb?usb->check(others,status,error):others();
  const bool retained=actual();return accepted&&retained;
}
template<class Raw,class Sysio,class NoUSB> bool retain_nousb_diagnostic_publication(
    const Status& status,Raw* raw,Sysio* sysio,NoUSB* usb,std::string& error){
  const auto actual=[&]{return (!usb||usb->bound(status,error))&&bound_diagnostic_publication(status,raw,sysio,error);};
  if(!actual())return false;
  const auto others=[&]{return retain_diagnostic_publication(status,raw,sysio,error);};
  const bool accepted=usb?usb->check(others,status,error):others();
  const bool retained=actual();return accepted&&retained;
}

// The strict admission observer is invoked with UNKNOWN global writer/lifetime
// Frozen NoWD is the outermost verifier. Its last callback may affect any
// sibling relation, so POST checks ALL companions, even Raw/Sysio/Input OFF.
template<class Raw,class Sysio,class Input,class NoUSB,class NoWD> bool retain_device_diagnostic_publication(
    const Status& status,Raw* raw,Sysio* sysio,Input* input,NoUSB* usb,NoWD* wd,std::string& error){
  const auto actual=[&]{return (!wd||wd->bound(status,error))&&(!usb||usb->bound(status,error))&&
    (!input||input->bound(status,error))&&bound_diagnostic_publication(status,raw,sysio,error);};
  if(!actual())return false;
  const auto others=[&](std::string& why){return retain_nousb_diagnostic_publication(status,raw,sysio,input,usb,why);};
  const bool accepted=wd?wd->check(others,status,error):others(error);
  const bool retained=actual();return accepted&&retained;
}
template<class Raw,class Sysio,class NoUSB,class NoWD> bool retain_device_diagnostic_publication(
    const Status& status,Raw* raw,Sysio* sysio,NoUSB* usb,NoWD* wd,std::string& error){
  const auto actual=[&]{return (!wd||wd->bound(status,error))&&(!usb||usb->bound(status,error))&&
    bound_diagnostic_publication(status,raw,sysio,error);};
  if(!actual())return false;
  const auto others=[&](std::string& why){return retain_nousb_diagnostic_publication(status,raw,sysio,usb,why);};
  const bool accepted=wd?wd->check(others,status,error):others(error);
  const bool retained=actual();return accepted&&retained;
}

// contracts until an actual retained Root lease is implemented. Return true
// means a valid diagnostic was published, never that Root was admitted.
bool capture(uint64_t generation,const std::function<bool()>& frozen,
             const observe::Partial&,Status&,std::string& error,
             const NativeIdentityCut* cut=nullptr,
             native_lifecycle::RawFrame<NativeIdentityCut>* raw_frame=nullptr);
bool write_trace(const Status&,uint64_t tick,uint64_t actor,uint64_t sequence,
                 const std::string& path,std::string& error,
                 native_lifecycle::RawFrame<NativeIdentityCut>* raw_frame=nullptr
#if defined(EMUCAP_RPCS3_SYSIO_CONTINUATION) || defined(EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1)
                 ,sysio_native::Publication* sysio=nullptr
#endif
#ifdef EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1
                 ,native_mcp_input::CaptureRead* input=nullptr
                 ,const std::function<bool(std::string&)>& physical={}
#endif
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
                 ,private_nousb::Publication* nousb=nullptr
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
                 ,nowd_publication::Companion* nowd=nullptr
#endif
);
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
bool capture_collected(uint64_t,const std::function<bool()>&,const observe::Partial&,Status&,std::string&,
    native_class_collection::Frames&,const NativeIdentityCut*,native_lifecycle::RawFrame<NativeIdentityCut>*);
bool write_trace_collected(native_class_collection::Frames&,const Status&,uint64_t tick,uint64_t actor,uint64_t sequence,
                 const std::string& path,std::string& error,
                 native_lifecycle::RawFrame<NativeIdentityCut>* raw_frame=nullptr
#if defined(EMUCAP_RPCS3_SYSIO_CONTINUATION) || defined(EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1)
                 ,sysio_native::Publication* sysio=nullptr
#endif
#ifdef EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1
                 ,native_mcp_input::CaptureRead* input=nullptr
                 ,const std::function<bool(std::string&)>& physical={}
#endif
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
                 ,private_nousb::Publication* nousb=nullptr
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
                 ,nowd_publication::Companion* nowd=nullptr
#endif
);
#endif
// Explicit private Native diagnostic: exercise the real consumer under a valid
// held boundary with stale/incomplete origin metadata. No Guest mutation.
bool test_provenance_rejections(uint64_t,const std::function<bool()>&,
    const observe::Partial&,std::vector<std::string>& verified,std::string& error);
}
