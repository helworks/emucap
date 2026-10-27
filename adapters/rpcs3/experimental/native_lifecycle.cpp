// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_lifecycle.h"
#include "native_profile.h"
#include "Emu/IdManager.h"
#include "Emu/System.h"

namespace emucap_rpcs3::native_lifecycle {
bool capture(const native_root::NativeIdentityCut& cut,const observe::Partial& source,
    const std::function<bool()>& frozen,std::span<const lifecycle_state::ContainerRef> containers,
    lifecycle_state::Individual& output,std::string& error,NativeRawFrame* raw_frame) {
  const auto& origin=source.identity_origin;
  const lifecycle_state::Origin expected{origin.generation,origin.serial,origin.reader,origin.idm_lock};
  const auto held=retain_capture(cut,source,frozen);
  std::optional<raw_spu_lease::Snapshot> raw_globals;
  lifecycle_state::VerifyDependencies class_dependencies=[&](
      lifecycle_state::Family family,bool,uint64_t generation,std::string& why) {
    if(generation!=expected.generation||!held(expected,why))return false;
    switch(family) {
    case lifecycle_state::Family::default_sys_fs_container:
      // Exactly id/cap/used. Both field writers in sys_fs take source.mutex;
      // the actual reader obtains that same mutex and validates borrowed IDs.
      // This certifies no asynchronous file payload or external IO service.
      return held(expected,why);
    case lifecycle_state::Family::save_lv2_tag: {
      native_profile::Receipt birth;
      if(!native_profile::read(birth,why))return false;
      if(Emu.DeserialManager()) {
        why="save_lv2_tag: native deserialization is active";return false;
      }
      if(!lifecycle_state::native_save_entry_gate_enabled_v1()) {
        why="save_lv2_tag: actual serializer entry is not enrolled";return false;
      }
      // Loaded is a restore-constructor write excluded by the sealed private
      // profile. Saved is guarded at the actual out-of-line serializer entry;
      // the physical Reader remains retained until Root publication finishes.
      return held(expected,why);
    }
    case lifecycle_state::Family::raw_spu_cleanup: {
#ifdef EMUCAP_RPCS3_RAW_SPU_LEASE
      if(raw_frame) {
        if(!raw_frame->bound(cut,source,why))return false;
        if(!raw_spu_lease::try_hold_raw_class(cut,expected,raw_frame->verifier(),raw_frame->raw(),why))return false;
        raw_spu_lease::Snapshot observed;
        if(!raw_frame->raw().snapshot(expected,observed,why))return false;
        raw_globals=observed;
        return raw_frame->check(why)&&held(expected,why);
      }
#else
      (void)raw_frame;
#endif
      why="raw_spu_cleanup: pre-IDM raw/isolated-SPU counter and slot writers lack a retained class lease";
      return false;
    }
    }
    why="unknown lifecycle family";return false;
  };
  lifecycle_state::Individual result;
  if(!lifecycle_state::capture_individual(expected,containers,held,class_dependencies,result,error))return false;
  for(auto& row:result.families)if(row.family==lifecycle_state::Family::raw_spu_cleanup&&
      row.outcome!=lifecycle_state::Outcome::unsupported) {
    if(!raw_frame||!raw_globals||!raw_frame->bound(cut,source,error)||!raw_frame->check(error))return false;
    // All SIX actual globals, under the same retained native class mutex.
    // snapshot rejected inconsistent/nonzero values; never clamp or invent.
    row.words.emplace_back("g_raw_spu_ctr",raw_globals->count);
    for(size_t i=0;i<raw_globals->ids.size();++i)
      row.words.emplace_back("g_raw_spu_id."+std::to_string(i),raw_globals->ids[i]);
  }
  if(!held(expected,error))return false;
  output=std::move(result);error.clear();return true;
}
}
