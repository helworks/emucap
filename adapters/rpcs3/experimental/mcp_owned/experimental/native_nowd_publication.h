// Frozen Gibbs companion + owned diagnostic JSON. No canonical Root proof.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "Emu/RSX/RSXThread.h"
#include "NoWDPublication.h"
#include "emucap_producer.h"
namespace emucap_rpcs3::nowd_publication {
class Companion final:public NoWDPublication {
  private_watchdog::ReceiptV1 receipt_;
public:
  using NoWDPublication::NoWDPublication;
  bool acquire(const std::function<bool()>& frozen,std::string& error){
    return NoWDPublication::acquire(frozen,error)&&NoWDPublication::diagnostic(receipt_,error);
  }
  emucap_producer::Json json()const{
    using emucap_producer::Json;
    auto u=[](uint64_t v){return Json(static_cast<unsigned long long>(v));};
    auto result=Json::object();result.set("schema",u(1));result.set("status",Json("captured"));
    result.set("generation",u(receipt_.generation));result.set("capture_serial",u(receipt_.serial));
    result.set("birth_epoch",u(receipt_.birth_epoch));result.set("diagnostic_only",Json(true));
    result.set("canonical_admission",Json(false));result.set("kernel_witness",Json(false));
    result.set("full_kernel_devices",Json(false));result.set("public_state",Json(false));
    auto values=Json::array();for(const auto& word:receipt_.words){auto item=Json::object();
      item.set("key",Json(word.first));item.set("value",u(word.second));values.push(std::move(item));}
    result.set("values",values);return result;
  }
};
}
