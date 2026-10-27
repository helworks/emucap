// Direct producer wiring for the existing three typed lifecycle projections.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "native_root.h"
#include "emucap_rpcs3_lifecycle_state.h"
#include "raw_spu_lease.h"
namespace emucap_rpcs3::native_lifecycle {
// Own this nonmovable frame locally AFTER the actual FXO Reader/IDM cut.
// Its lease remains held even on failure, through serialization/publication.
template<class Cut> class RawFrame {
  const Cut& cut_;observe::Partial& source_;
  const observe::IdentityOrigin expected_;
  const uint64_t generation_,serial_;
  const bool exact_;
  const std::thread::id owner_=std::this_thread::get_id();
  std::function<bool()> frozen_;
  std::function<bool(std::string&)> direct_;
  raw_spu_lease::RawClassLease raw_;
  std::optional<lifecycle_state::Individual> lifecycle_;
  bool complete_=false,revoked_=false;
  bool reject(std::string& error,const char* why){revoked_=true;error=why;return false;}
  bool same(std::string& error) {
    const auto& origin=source_.identity_origin;
    if(revoked_||!generation_||!serial_||!exact_||source_.capture_generation!=generation_||
       source_.capture_serial!=serial_||source_.capture_complete!=complete_||
       source_.exact_identity_complete!=exact_||origin.generation!=expected_.generation||
       origin.serial!=expected_.serial||origin.reader!=expected_.reader||origin.idm_lock!=expected_.idm_lock||
       (complete_&&source_.lifecycle!=lifecycle_))
      return reject(error,"Raw Root capture envelope changed or was prematurely completed");
    if(!cut_.actual(expected_,error)){revoked_=true;return false;}
    return true;
  }
  bool verify(const lifecycle_state::Origin& requested,std::string& error) {
    if(requested!=origin())return reject(error,"Raw Root requested foreign capture");
    if(!actual(error))return false;
    bool accepted=false;
#if defined(__cpp_exceptions)
    try {
#endif
      accepted=frozen_&&frozen_();
#if defined(__cpp_exceptions)
    }catch(...){(void)actual(error);return reject(error,"Raw Root callback threw");}
#endif
    const bool retained=actual(error); // also AFTER the FINAL true callback
    if(!accepted&&retained)return reject(error,"Raw Root callback rejected");
    return accepted&&retained;
  }
public:
  RawFrame(const Cut& cut,observe::Partial& source,std::function<bool()> frozen,
      std::function<bool(std::string&)> direct)
    :cut_(cut),source_(source),expected_(source.identity_origin),
     generation_(source.capture_generation),serial_(source.capture_serial),
     exact_(source.exact_identity_complete),frozen_(std::move(frozen)),direct_(std::move(direct)){}
  RawFrame(const RawFrame&)=delete;RawFrame& operator=(const RawFrame&)=delete;
  RawFrame(RawFrame&&)=delete;RawFrame& operator=(RawFrame&&)=delete;
  lifecycle_state::Origin origin()const{return {expected_.generation,expected_.serial,expected_.reader,expected_.idm_lock};}
  raw_spu_lease::RawClassLease& raw(){return raw_;}
  bool bound(const Cut& cut,const observe::Partial& source,std::string& error) {
    if(&cut!=&cut_||&source!=&source_)return reject(error,"Raw Root frame bound to another source/cut");
    return actual(error);
  }
  const auto& lifecycle()const{return lifecycle_;}
  auto verifier(){return [this](const lifecycle_state::Origin& requested,std::string& error){return verify(requested,error);};}
  bool actual(std::string& error) {
    // Foreign threads return before touching source/mutex/caller callbacks.
    if(owner_!=std::this_thread::get_id()){error="Raw Root frame belongs to another thread";return false;}
    if(!same(error))return false;
    const bool held=direct_&&direct_(error);
    if(!same(error))return false;
    if(!held)return reject(error,"Raw Root actual boundary revoked");
    return true;
  }
  bool check(std::string& error) {
    if(owner_!=std::this_thread::get_id()){error="Raw Root frame belongs to another thread";return false;}
    return raw_.engaged()?raw_.check(origin(),error):verify(origin(),error);
  }
  bool complete(std::string& error) {
    if(complete_||!check(error))return false;
    lifecycle_=source_.lifecycle;
    // Owner-only transition AFTER all providers. No callback between the
    // expected mode and actual source mode changes; all other fields fixed.
    complete_=true;source_.capture_complete=true;
    return actual(error);
  }
};
using NativeRawFrame=RawFrame<native_root::NativeIdentityCut>;
// The producer runs while the whole observation is still IN PROGRESS.
// Freeze that mode, all top-level provenance, and the expected origin; a
// callback may neither restamp nor prematurely complete/downgrade the capture.
template<class Cut> auto retain_capture(const Cut& cut,const observe::Partial& source,
    const std::function<bool()>& frozen) {
  const auto expected=source.identity_origin;
  const auto generation=source.capture_generation,serial=source.capture_serial;
  const bool complete=source.capture_complete,exact=source.exact_identity_complete;
  return [&cut,&source,expected,generation,serial,complete,exact,frozen](
      const lifecycle_state::Origin& requested,std::string& error) {
    const auto same=[&] {
      const auto& current=source.identity_origin;
      if(!exact||!generation||!serial||source.capture_generation!=generation||
         source.capture_serial!=serial||source.capture_complete!=complete||
         source.exact_identity_complete!=exact||current.generation!=expected.generation||
         current.serial!=expected.serial||current.reader!=expected.reader||current.idm_lock!=expected.idm_lock||
         requested!=lifecycle_state::Origin{expected.generation,expected.serial,expected.reader,expected.idm_lock}) {
        error="lifecycle producer capture provenance changed or is foreign";return false;
      }
      return cut.actual(expected,error);
    };
    if(!same())return false;
    bool accepted=false;
#if defined(__cpp_exceptions)
    try {
#endif
      if(frozen)accepted=frozen();
#if defined(__cpp_exceptions)
    }catch(...){(void)same();error="lifecycle producer callback threw";return false;}
#endif
    const bool still_retained=same();
    if(!accepted&&still_retained)error="lifecycle producer frozen callback rejected";
    return accepted&&still_retained;
  };
}
// No class is admitted from a generic pause bit. Missing class-specific proof
// yields unsupported, without invoking that family's Native reader.
bool capture(const native_root::NativeIdentityCut&,const observe::Partial&,
    const std::function<bool()>& frozen,std::span<const lifecycle_state::ContainerRef>,
    lifecycle_state::Individual&,std::string&,NativeRawFrame* raw_frame=nullptr);
}
