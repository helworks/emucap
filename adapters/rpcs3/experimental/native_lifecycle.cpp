// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_lifecycle.h"
#include "native_profile.h"
#include "Emu/IdManager.h"
#include "Emu/System.h"

namespace emucap_rpcs3::native_lifecycle {
bool capture(const native_root::NativeIdentityCut& cut,const observe::Partial& source,
    const std::function<bool()>& frozen,std::span<const lifecycle_state::ContainerRef> containers,
    lifecycle_state::Individual& output,std::string& error) {
  const auto& origin=source.identity_origin;
  const lifecycle_state::Origin expected{origin.generation,origin.serial,origin.reader,origin.idm_lock};
  const auto held=retain_capture(cut,source,frozen);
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
    case lifecycle_state::Family::raw_spu_cleanup:
      why="raw_spu_cleanup: pre-IDM raw/isolated-SPU counter and slot writers lack a retained class lease";
      return false;
    }
    why="unknown lifecycle family";return false;
  };
  return lifecycle_state::capture_individual(expected,containers,held,class_dependencies,output,error);
}
}
