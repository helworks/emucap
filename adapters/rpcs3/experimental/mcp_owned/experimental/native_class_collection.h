// Fixed Native bindings. Never construct these from diagnostic JSON/receipts.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "class_collection.h"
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
public:
  Frames(USBFrame* usb,WDFrame* wd):LivePair(usb,wd),usb_(bool(usb)),wd_(bool(wd)){}
  bool selected(std::string& error){
    if(!actual(error))return false;
    if(usb_!=private_nousb::guest_unavailable_v1()||wd_!=private_watchdog::guest_unavailable_v1()) {
      error="collecting Root lost actual profile frames";return false;
    }
    return true;
  }
};
}
