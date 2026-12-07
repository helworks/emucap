// Fixed Native bindings. Never construct these from diagnostic JSON/receipts.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "class_collection.h"
#include "class_policy_context.h"
#include "native_nousb_profile.h"
#include "native_watchdog_profile.h"
#include "emucap_rpcs3_observation_guard.h"
#include "Emu/RSX/RSXThread.h"
namespace emucap_rpcs3::native_class_collection {
using DirectGuard=observation_guard::Guard<&::rsx::get_current_renderer>;
struct USBPolicy {
  static std::string family(){return "named_thread<usb_handler_thread>";}
  static std::string prefix(){return "collecting.nousb.v1.";}
  static uint64_t layout(){return private_nousb::ClassLeaseV1::collection_hotplug_v1()?1:2;}
  static auto schema(){return class_collection::usb_schema(layout()==1);}
  static bool receipt(const private_nousb::ReceiptV1& r){return r.resources_not_started&&r.worker_finished&&r.joined;}
  static bool snapshot(private_nousb::ClassLeaseV1& lease,private_nousb::ReceiptV1& output,std::string& error){
    return lease.snapshot_collection_v1(output,error);
  }
};
struct WDPolicy {
  static std::string family(){return "named_thread<watchdog_t>";}
  static std::string prefix(){return "collecting.nowd.v1.";}
  static uint64_t layout(){return 1;}
  static auto schema(){return class_collection::wd_schema();}
  static bool receipt(const private_watchdog::ReceiptV1&){return true;}
  static bool snapshot(private_watchdog::ClassLeaseV1& lease,private_watchdog::ReceiptV1& output,std::string& error){
    return lease.snapshot(output,error);
  }
};
struct USBAcquire {
  static bool hold(const native_root::NativeIdentityCut& cut,const observe::IdentityOrigin& origin,
      const std::function<bool()>& frozen,private_nousb::ClassLeaseV1& lease,std::string& error){
    return private_nousb::try_hold_v1(cut,origin,frozen,lease,error);
  }
};
struct WDAcquire {
  static bool hold(const native_root::NativeIdentityCut& cut,const observe::IdentityOrigin& origin,
      const std::function<bool()>& frozen,private_watchdog::ClassLeaseV1& lease,std::string& error){
    return private_watchdog::try_hold_v1(cut,origin,frozen,lease,error);
  }
};
using USBFrame=class_collection::Frame<native_root::NativeIdentityCut,observe::Partial,DirectGuard,
    private_nousb::ClassLeaseV1,private_nousb::ReceiptV1,USBPolicy,USBAcquire>;
using WDFrame=class_collection::Frame<native_root::NativeIdentityCut,observe::Partial,DirectGuard,
    private_watchdog::ClassLeaseV1,private_watchdog::ReceiptV1,WDPolicy,WDAcquire>;
// Concrete nonmovable Root interface, with no constructor from payload data.
class Frames final:public class_collection::LivePair<USBFrame,WDFrame> {
  bool usb_,wd_;
  std::unique_ptr<fxo_admission::ClassContext> policy_;
public:
  Frames(USBFrame* usb,WDFrame* wd):LivePair(usb,wd),usb_(bool(usb)),wd_(bool(wd)){}
  bool selected(std::string& error){
    if(!actual(error))return false;
    if(usb_!=private_nousb::guest_unavailable_v1()||wd_!=private_watchdog::guest_unavailable_v1()) {
      error="collecting Root lost actual profile frames";return false;
    }
    return true;
  }
  fxo_admission::ClassContext* policy(const native_root::NativeIdentityCut& cut,
      const observe::Partial& source,std::string& error) {
    if(!selected(error)||!bound(cut,source,error))return nullptr;
    if(!policy_)policy_.reset(new fxo_admission::ClassContext(*this,cut,source));
    if(&policy_->cut_!=&cut||&policy_->source_!=&source) {
      error="class policy cannot rebind its source/cut";return nullptr;
    }
    return policy(error);
  }
  fxo_admission::ClassContext* policy(std::string& error) {
    if(!actual(error)||!policy_||!policy_->check(error))return nullptr;
    return policy_.get();
  }
};
}
namespace emucap_rpcs3::fxo_admission {
inline bool ClassContext::check(std::string& error) {
  // No borrowed source, frame, lock or callback access from another owner.
  if(owner_!=std::this_thread::get_id()){error="class policy belongs to another owner";return false;}
  if(revoked_||checking_){revoked_=true;error="class policy revoked/reentered";return false;}
  checking_=true;
  const auto same=[&] {
    if(source_.capture_generation!=generation_||source_.capture_serial!=serial_||
       source_.fxo_types!=census_||source_.raw_fxo_types!=raw_)return false;
    return frames_.selected(error)&&frames_.bound(cut_,source_,error);
  };
  bool held=false;
#if defined(__cpp_exceptions)
  try {
#endif
    held=same()&&frames_.check([]{return true;},error)&&same();
    if(held)for(const auto& payload:frames_.payloads())
      if(std::count(census_.begin(),census_.end(),payload.family)!=1)held=false;
#if defined(__cpp_exceptions)
  }catch(...){held=false;}
#endif
  checking_=false;
  if(!held||revoked_){revoked_=true;error="class policy lost live schema/source/cut/Registry hold";return false;}
  return true;
}
inline bool ClassContext::projection(std::string_view family,uint64_t generation,uint64_t serial,
    uint64_t& words,std::string& error) {
  words=0;
  if(!check(error))return false;
  if(generation!=generation_||serial!=serial_){revoked_=true;error="class policy generation/serial mismatch";return false;}
  for(const auto& payload:frames_.payloads())if(payload.family==family)words=payload.words.size();
  return check(error);
}
inline bool ClassContext::rows(const native_root::Status& status,std::string& error) {
  // Reject a foreign owner before touching the borrowed Status. The private
  // owned value keeps row iterators/names valid across verifier callbacks.
  if(owner_!=std::this_thread::get_id())return check(error);
  const auto expected=status;
  if(!check(error))return false;
  if(expected.admitted||expected.generation!=generation_||expected.capture_serial!=serial_||
     !frames_.bound(expected.generation,expected.capture_serial,expected.collected_payloads,error))return false;
  std::vector<std::string> seen;
  for(const auto& row:expected.families) {
    Rule rule;uint64_t words=0;
    if(!classify(row.name,*this,expected.generation,expected.capture_serial,rule,words,error))return false;
    if(row.canonical_eligible!=(words!=0)){error="Root contextual eligibility changed";return false;}
    if(!words) {
      if((row.name=="named_thread<usb_handler_thread>"||row.name=="named_thread<watchdog_t>")&&
         (row.typed_capture||row.words||row.category!="unreviewed")) {
        error="inactive class cannot publish contextual typed metadata";return false;
      }
      continue;
    }
    const auto& raw=raw_.empty()?census_:raw_;
    if(row.raw_index>=raw.size()||raw[row.raw_index]!=row.name||row.raw_name!=row.name||
       row.generation!=generation_||row.category!="projected"||!row.typed_capture||row.words!=words||
       std::find(seen.begin(),seen.end(),row.name)!=seen.end()) {
      error="Root contextual typed row does not belong to live Frames";return false;
    }
    seen.push_back(row.name);
  }
  if(seen.size()!=expected.collected_payloads.size()){error="Root contextual typed row missing";return false;}
  if(!check(error))return false;
  // This comparison is LAST and callback-free. The writer's FINAL can never
  // accept metadata changed by that last verifier or a later sibling check.
  if(status!=expected){revoked_=true;error="Root contextual Status changed during verifier callbacks";return false;}
  return true;
}
}
