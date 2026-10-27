// Direct producer wiring for the existing three typed lifecycle projections.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "native_root.h"
#include "emucap_rpcs3_lifecycle_state.h"
namespace emucap_rpcs3::native_lifecycle {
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
    lifecycle_state::Individual&,std::string&);
}
