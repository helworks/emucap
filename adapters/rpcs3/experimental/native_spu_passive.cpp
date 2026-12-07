#include "stdafx.h"
#include "native_spu_passive.h"
#include "emucap_rpcs3_observation_guard.h"
#include "Emu/IdManager.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/Cell/lv2/sys_spu.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "Emu/Cell/lv2/sys_interrupt.h"
#include "Emu/Cell/lv2/sys_memory.h"
#include "Emu/RSX/RSXThread.h"
namespace emucap_rpcs3::native_spu_passive {
bool capture(const Lease&lease,Result&output,std::string&error){
 if(!lease.generation||!lease.verify){error="SPU passive capture requires actual retained all-writer lease";return false;}
 observation_guard::Guard<&::rsx::get_current_renderer> guard(lease.generation,[&]{return lease.verify(lease.generation,error);});
 if(!guard.check(error))return false;
 kernel::References kernel_refs;spu_group::References group_refs;spu_device::References device_refs;
 bool ok=true;
 auto add=[&](spu_group::ReferenceKind kind,const void*pointer,uint32_t id){ok=ok&&group_refs.add(kind,pointer,id,error);};
 if(g_fxo->is_init<id_manager::id_map<named_thread<ppu_thread>>>())
  idm::select<named_thread<ppu_thread>>([&](u32 id,ppu_thread&cpu){
   ok=ok&&kernel_refs.add_ppu(cpu,error);add(spu_group::ReferenceKind::ppu,&cpu,id);
  },idm::unlocked);
 if(g_fxo->is_init<id_manager::id_map<named_thread<spu_thread>>>())
  idm::select<named_thread<spu_thread>>([&](u32 id,named_thread<spu_thread>&cpu){
   ok=ok&&kernel_refs.add_spu(static_cast<spu_thread&>(cpu),error);
   add(spu_group::ReferenceKind::spu,&cpu,id);
  },idm::unlocked);
 if(g_fxo->is_init<id_manager::id_map<lv2_spu_group>>())
  idm::select<lv2_spu_group>([&](u32,lv2_spu_group&group){ok=ok&&device_refs.add_group(group,error);},idm::unlocked);
 if(g_fxo->is_init<id_manager::id_map<lv2_memory_container>>())
  idm::select<lv2_memory_container>([&](u32 id,lv2_memory_container&container){
   add(spu_group::ReferenceKind::container,&container,id);
  },idm::unlocked);
 if(g_fxo->is_init<lv2_memory_container>())
  add(spu_group::ReferenceKind::container,g_fxo->try_get<lv2_memory_container>(),UINT32_MAX);
 if(g_fxo->is_init<id_manager::id_map<lv2_obj>>()){
  idm::select<lv2_obj,lv2_event_queue>([&](u32 id,lv2_event_queue&queue){
   ok=ok&&kernel_refs.add_event_queue(queue,error)&&device_refs.add_event_queue(queue,error);
   add(spu_group::ReferenceKind::queue,&queue,id);
  },idm::unlocked);
  idm::select<lv2_obj,lv2_int_tag>([&](u32,lv2_int_tag&tag){ok=ok&&device_refs.add_interrupt_tag(tag,error);},idm::unlocked);
 }
 if(!ok||!guard.check(error))return false;
 Result result;
 const spu_group::Boundary group_boundary{lease.generation,[&](uint64_t requested,std::string&why){
  if(requested!=lease.generation){why="SPU group requested foreign generation";return false;}
  return guard.check(why);
 }};
 if(g_fxo->is_init<id_manager::id_map<lv2_spu_group>>())
  idm::select<lv2_spu_group>([&](u32,lv2_spu_group&group){
   if(!ok)return;spu_group::State state;
   ok=spu_group::capture(group,group_boundary,group_refs,state,error);
   if(ok)result.groups.push_back(std::move(state));
  },idm::unlocked);
 if(g_fxo->is_init<id_manager::id_map<lv2_obj>>())
  idm::select<lv2_obj,lv2_event_queue>([&](u32 id,lv2_event_queue&queue){
   if(!ok)return;kernel::State state;
   ok=kernel::capture_event_queue(id,queue,kernel_refs,state,error);
   if(ok)result.event_queues.push_back(std::move(state));
  },idm::unlocked);
 // Reservation callbacks cannot bless a revoked boundary, including the LAST
 // callback before project() publishes output.
 const spu_device::ReservationReader reservation=[&](uint32_t address,spu_device::ReservationBacking&backing,std::string&why){
  if(!guard.check(why))return false;
  if(!lease.reservation){why="SPU reservation requires existing real backing/stamp reader";return false;}
  const bool read=lease.reservation(address,backing,why);
  return guard.check(why)&&read;
 };
 if(g_fxo->is_init<id_manager::id_map<named_thread<spu_thread>>>())
  idm::select<named_thread<spu_thread>>([&](u32,spu_thread&cpu){
   if(!ok||!guard.check(error)){ok=false;return;}
   uint32_t group_id=0;
   if(!device_refs.resolve(spu_device::ReferenceKind::group,cpu.group,group_id,error)){ok=false;return;}
   auto phase=spu_device::Phase::initialized;
   if(cpu.get_type()==spu_type::threaded){
    if(!group_id){error="threaded SPU has no pinned group";ok=false;return;}
    const auto status=cpu.status_npc.load();
    const bool ran=cpu.group->stop_count.load()!=0||status.status!=0;
    phase=ran?spu_device::Phase::initialized:spu_device::Phase::constructed;
   }
   spu_device::State state;
   // These obligations derive from the caller's verified physical holds above;
   // missing verifier never reaches this accessor and no default is invented.
   ok=spu_device::capture(cpu,{phase,lease.generation,true,true,true},device_refs,reservation,state,error);
   if(ok&&guard.check(error))result.devices.push_back(std::move(state));else ok=false;
  },idm::unlocked);
 if(!ok||!guard.check(error))return false;
 if(!kernel::canonicalize(result.event_queues,error))return false;
 auto by_id=[](const auto&a,const auto&b){return a.guest_id<b.guest_id;};
 std::sort(result.groups.begin(),result.groups.end(),by_id);std::sort(result.devices.begin(),result.devices.end(),by_id);
 if(!guard.check(error))return false;
 output=std::move(result);error.clear();return true;
}
}
