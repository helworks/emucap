// Native binding only: SAME cut/actual class lease/actual renderer Guard.
// Diagnostic only; does not add any canonical Root proof or policy receipt.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "native_nousb_profile.h"
#include "nousb_publication.h"
#include "emucap_rpcs3_observation_guard.h"
#include "emucap_producer.h"
#include "Emu/RSX/RSXThread.h"
namespace emucap_rpcs3::private_nousb {
using PublicationGuard=observation_guard::Guard<&::rsx::get_current_renderer>;
class Publication final:public nousb_publication::Publication<native_root::NativeIdentityCut,
    observe::Partial,ClassLeaseV1,ReceiptV1> {
  using Base=nousb_publication::Publication<native_root::NativeIdentityCut,observe::Partial,ClassLeaseV1,ReceiptV1>;
public:
  Publication(const native_root::NativeIdentityCut& cut,const observe::Partial& source,
      const std::function<bool()>& frozen,PublicationGuard& direct,
      std::function<bool(std::string&)> companions)
    :Base(cut,source,frozen,[&direct,companions=std::move(companions)](std::string& why){
      if(!direct.actual(why))return false;
      const bool held=companions&&companions(why);
      const bool retained=direct.actual(why);
      return held&&retained;
    }){}
  bool acquire(std::string& error){
    return Base::acquire([](const auto& cut,const auto& origin,const auto& current,
        ClassLeaseV1& lease,std::string& why){return try_hold_v1(cut,origin,current,lease,why);},error);
  }
  emucap_producer::Json json()const{
    using emucap_producer::Json;
    auto u=[](uint64_t value){return Json(static_cast<unsigned long long>(value));};
    auto result=Json::object();result.set("schema",u(1));
    result.set("status",Json(captured()?"captured":"unsupported"));result.set("reason",Json(reason()));
    result.set("generation",u(generation()));result.set("capture_serial",u(serial()));
    result.set("mode",Json("digital-nousb-v1"));result.set("diagnostic_only",Json(true));
    result.set("canonical_admission",Json(false));result.set("kernel_witness",Json(false));
    result.set("full_kernel_devices",Json(false));result.set("public_state",Json(false));
    result.set("class_same_identity",Json(captured()));
    if(const auto* r=receipt()){
      result.set("birth_epoch",u(r->birth_epoch));
      result.set("resources_not_started",Json(r->resources_not_started));
      result.set("worker_finished",Json(r->worker_finished));result.set("joined",Json(r->joined));
      auto values=Json::array();for(const auto& word:r->words){auto item=Json::object();
        item.set("key",Json(word.first));item.set("value",u(word.second));values.push(std::move(item));}
      result.set("values",values);
    }
    return result;
  }
};
}
