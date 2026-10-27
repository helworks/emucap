// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "raw_spu_lease.h"
#include "native_root.h"
#include "native_profile.h"
#include "emucap_rpcs3_observation_guard.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/IdManager.h"
#include "Emu/System.h"
#include "Emu/RSX/RSXThread.h"

namespace emucap_rpcs3::raw_spu_lease {
bool try_hold_raw_class(const native_root::NativeIdentityCut& cut,const Origin& origin,
    const VerifyCut& verify,RawClassLease& output,std::string& error) {
  const observe::IdentityOrigin expected{origin.generation,origin.serial,origin.reader,origin.idm_lock};
  // Physical FXO lease precedes even the renderer accessor in Guard's ctor.
  if(!cut.actual(expected,error))return false;
  auto boundary=std::make_shared<observation_guard::Guard<&::rsx::get_current_renderer>>(
      origin.generation,std::function<bool()>{});
  detail::Access access;
  access.actual=[&cut,expected,origin,boundary](const Origin& requested,std::string& why){
    if(requested!=origin){why="raw-SPU requested a foreign capture origin";return false;}
    return cut.actual(expected,why)&&boundary->actual(why)&&cut.actual(expected,why);
  };
  access.no_restore=[](std::string& why){
    native_profile::Receipt birth;
    if(!native_profile::read(birth,why))return false;
    if(Emu.DeserialManager()){why="raw-SPU native deserialization is active";return false;}
    if(!detail::loader_entries_enrolled_v1()){
      why="raw-SPU standalone loaders lack actual enrolled entry frames";return false;
    }
    return true;
  };
  access.try_lock=[](std::string& why){return detail::try_lock_limits_v1(why);};
  access.no_raw_actors=[](std::string& why){
    // No get()/constructor of an absent ID-map family. The SAME caller IDM
    // read lock pins every object and excludes import/withdraw during this scan.
    if(!g_fxo->is_init<id_manager::id_map<named_thread<spu_thread>>>())return true;
    bool known=true;
    idm::select<named_thread<spu_thread>>([&](u32,const spu_thread& cpu){
      switch(cpu.get_type()) {
      case spu_type::threaded:break;
      case spu_type::raw:case spu_type::isolated:default:known=false;break;
      }
    },idm::unlocked);
    if(!known)why="raw/isolated or unknown native SPU actor remains unsupported";
    return known;
  };
  access.read_globals=[](Snapshot& output,std::string&){
    static_assert(std::size(spu_thread::g_raw_spu_id)==5);
    Snapshot result;result.count=spu_thread::g_raw_spu_ctr.load();
    for(std::size_t i=0;i<result.ids.size();++i)result.ids[i]=spu_thread::g_raw_spu_id[i].load();
    output=result;return true;
  };
  return detail::admit(origin,verify,std::move(access),output,error);
}
}
