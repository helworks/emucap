// Included by the Docker driver after actual native fields + controlled owner.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_fifo_state.h"
#include "scheduler.h"
#include <bit>
#include <cstdlib>
#include <iostream>
#include <shared_mutex>
#include <thread>
namespace f=emucap_rpcs3::fifo_state;
namespace {
unsigned checks=0,verifications=0,queries=0;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}
emucap_rpcs3::DeterministicScheduler core;
emucap_rpcs3::DeterministicScheduler::DeviceEvent event{};
f::ActualStamp metadata{17,1,2,3,1,0,0,true,true};
bool reader_known=true,lifetimes=true;
std::uint64_t word(const f::State& state,const std::string& key){
  for(const auto& [name,value]:state.words)if(name==key)return value;
  check(false,key.c_str());return 0;
}
bool actual(const rsx::thread&,const rsx::FIFO::FIFO_control&,f::ActualStamp& out,std::string&) noexcept {
  ++queries;if(!reader_known)return false;
  out=metadata;const auto position=core.position();out.tick=position.tick;out.sequence=position.sequence;
  out.active_delegate=core.is_owner(1);return true;
}
bool other_reader(const rsx::thread& r,const rsx::FIFO::FIFO_control& c,f::ActualStamp& out,std::string& e) noexcept {
  return actual(r,c,out,e);
}
}
namespace emucap_rpcs3::fifo_state {
// Test-only friend injected into a temporary header, NEVER production overlay.
struct TestAccess {
  using F=rsx::FIFO::FIFO_control;
  static auto fields(){return std::array<std::pair<const char*,u32 F::*>,9>{{
    {"internal_get",&F::m_internal_get},{"memwatch.addr",&F::m_memwatch_addr},
    {"memwatch.cmp",&F::m_memwatch_cmp},{"command.reg",&F::m_command_reg},
    {"command.inc",&F::m_command_inc},{"command.remaining",&F::m_remaining_commands},
    {"args.guest_addr",&F::m_args_ptr},{"command.raw",&F::m_cmd},{"cache.addr",&F::m_cache_addr}}};}
  static void fill(F& fifo,u32 size){fifo.m_cache_size=size;for(auto& row:fifo.m_cache)for(auto& v:row)v=std::byte{0x35};}
  static std::byte& byte(F& fifo,std::size_t index){return fifo.m_cache[index/128][index%128];}
  static void size(F& fifo,u32 size){fifo.m_cache_size=size;}
  static void thread(F& fifo,rsx::thread* owner){fifo.m_thread=owner;}
  static void ctrl(F& fifo,RsxDmaControl* ctrl){fifo.m_ctrl=ctrl;}
  static void map(F& fifo,const rsx::rsx_iomap_table* map){fifo.m_iotable=map;}
};
}
void exercise(const char* mode){
  using Access=f::TestAccess;
  auto owner=std::make_unique<rsx::thread>();RsxDmaControl ctrl{};
  owner->ctrl=&ctrl;owner->fifo_ctrl=std::make_unique<rsx::FIFO::FIFO_control>(owner.get());
  rsx::fixture_renderer=owner.get();cpu_thread::emucap_fifo_fixture_bind(owner.get());
  auto& fifo=*owner->fifo_ctrl;Access::fill(fifo,0);
  std::shared_lock<shared_mutex> retained_map_lease(owner->iomap_table.rs[0],std::try_to_lock);
  f::State out{{{"previous",0xfedcba9876543210ull}}},sentinel=out;std::string error;
  f::Boundary boundary{metadata.epoch,[&](const auto&,const auto&,std::uint64_t epoch,std::string&){++verifications;return lifetimes&&retained_map_lease.owns_lock()&&core.is_owner(1)&&epoch==metadata.epoch;}};
  check(!f::capture(*owner,boundary,out,error)&&out==sentinel&&!error.empty(),"unregistered trusted query is UNKNOWN");
  f::register_actual_turn_reader(actual);f::register_actual_turn_reader(actual);
  if(std::string_view(mode)=="null"||std::string_view(mode)=="swap"){
    if(std::string_view(mode)=="null")f::register_actual_turn_reader(nullptr);
    else f::register_actual_turn_reader(other_reader);
    f::register_actual_turn_reader(actual);
    check(!f::capture(*owner,boundary,out,error)&&out==sentinel&&!error.empty(),"null/different trusted provider poisons permanently");return;
  }
  check(f::capture(*owner,boundary,out,error)&&error.empty(),"real Core delegate + native FIFO fields captured");
  // Normal mode checks every query count; isolated P1 mode must reach the real
  // final-release symptom even when a temporary mutant drops those queries.
  check(verifications==3&&(std::string_view(mode)=="p1"||queries>=7),"three verifiers include FINAL with independent pre/post queries");
  const auto baseline=out;
  if(std::string_view(mode)=="p1"){
    unsigned n=0;out=sentinel;
    boundary.verify_owner_turn=[&](const auto&,const auto&,uint64_t,std::string&){if(++n==3)check(core.leave_device_delegate(1,event),"actual Core release at FINAL");return true;};
    check(!f::capture(*owner,boundary,out,error)&&out==sentinel&&!error.empty(),"LAST true callback releasing actual Core rejected with unchanged identities");
    check(n==3&&!core.is_owner(1)&&rsx::get_current_renderer()==owner.get()&&get_current_cpu_thread()==owner.get(),"P1 actual ownership lost, identities unchanged");
    cpu_thread::emucap_fifo_fixture_bind(nullptr);rsx::fixture_renderer=nullptr;return;
  }
  check(word(out,"cache.size")==0&&word(out,"args.guest_addr")==0,"actual zero size/address retained, no absent FIFO invented");
  for(const auto& [name,field]:Access::fields()){
    const auto old=fifo.*field;fifo.*field=0xffffffff;
    check(f::capture(*owner,boundary,out,error)&&word(out,name)==0xffffffff,"all scalar high/last bits retained");fifo.*field=old;
  }
  ctrl.put=0x80000003;ctrl.get=0xfffffffd;
  check(f::capture(*owner,boundary,out,error)&&word(out,"ctrl.put")==0x80000003&&word(out,"ctrl.get")==0xfffffffd,"RAW control low flags/high bits retained");
  check(ctrl.put.load()==0x80000003&&ctrl.get.load()==0xfffffffd,"capture never invokes mutating read_put/sync_get");ctrl.put=0;ctrl.get=0;
  for(u32 size:{0u,1u,7u,8u,9u,127u,128u,129u,1023u,1024u}){
    Access::fill(fifo,size);check(f::capture(*owner,boundary,out,error),"every cache boundary/partial word accepted");
    const auto original=out;
    if(size){Access::byte(fifo,size-1)=std::byte{0xff};check(f::capture(*owner,boundary,out,error)&&out!=original,"last defined cache byte matters");}
    if(size<1024){Access::byte(fifo,size)=std::byte{0xab};const auto after=out;check(f::capture(*owner,boundary,out,error)&&out==after,"undefined cache tail NEVER hashed");}
  }
  Access::size(fifo,1025);out=sentinel;
  check(!f::capture(*owner,boundary,out,error)&&out==sentinel,"oversized cache rejected atomically");Access::fill(fifo,0);
  auto failed=[&](const char* why){out=sentinel;check(!f::capture(*owner,boundary,out,error)&&out==sentinel&&!error.empty(),why);};
  auto base=boundary;boundary.verify_owner_turn={};failed("missing producer/lifetime proof UNKNOWN");boundary=base;
  lifetimes=false;failed("retained lifetime/writer exclusion required");lifetimes=true;
  retained_map_lease.unlock();owner->iomap_table.rs[0].lock();
  retained_map_lease=std::shared_lock<shared_mutex>(owner->iomap_table.rs[0],std::try_to_lock);
  failed("genuine native writer contention cannot produce a retained lease");owner->iomap_table.rs[0].unlock();
  retained_map_lease=std::shared_lock<shared_mutex>(owner->iomap_table.rs[0],std::try_to_lock);
  check(retained_map_lease.owns_lock(),"actual read lease retained again through capture");
  metadata.packet_boundary=false;failed("mid-fetch published cache size is not safe packet boundary");metadata.packet_boundary=true;
  reader_known=false;failed("unknown trusted actual turn fails closed");reader_known=true;
  boundary.turn_epoch=0;failed("zero epoch UNKNOWN");boundary.turn_epoch=metadata.epoch+1;failed("wrong requested epoch");boundary=base;
  auto saved=owner->fifo_ctrl.release();failed("unallocated FIFO is unsupported, never fake zero");owner->fifo_ctrl.reset(saved);
  Access::thread(fifo,nullptr);failed("unknown native thread reference");Access::thread(fifo,owner.get());
  Access::ctrl(fifo,nullptr);failed("unknown control reference");Access::ctrl(fifo,&ctrl);
  RsxDmaControl other_ctrl{};Access::ctrl(fifo,&other_ctrl);failed("foreign control reference rejected");Access::ctrl(fifo,&ctrl);
  Access::map(fifo,nullptr);failed("unknown IO table reference");Access::map(fifo,&owner->iomap_table);
  auto foreign=std::make_unique<rsx::rsx_iomap_table>();Access::map(fifo,foreign.get());failed("foreign IO table reference rejected");Access::map(fifo,&owner->iomap_table);
  cpu_thread::emucap_fifo_fixture_bind(nullptr);failed("actual current CPU binding required");cpu_thread::emucap_fifo_fixture_bind(owner.get());
  rsx::fixture_renderer=nullptr;failed("actual current renderer binding required");rsx::fixture_renderer=owner.get();
  auto reject_on=[&](unsigned call,const char* why){unsigned n=0;boundary=base;boundary.verify_owner_turn=[&](const auto&,const auto&,uint64_t,std::string&){return ++n!=call;};failed(why);check(n==call,"rejecting verifier is never retried");};
  for(unsigned i:{1u,2u,3u})reject_on(i,"before/after/FINAL producer rejection atomic");boundary=base;
  for(auto member:{&f::ActualStamp::epoch,&f::ActualStamp::source,&f::ActualStamp::domain,&f::ActualStamp::event_id,&f::ActualStamp::event_deadline}){
    unsigned n=0;const auto original=metadata;
    boundary.verify_owner_turn=[&](const auto&,const auto&,uint64_t,std::string&){if(++n==3)++(metadata.*member);return true;};
    failed("FULL actual stamp change in LAST true callback rejected");metadata=original;
  }
  unsigned n=0;boundary=base;boundary.verify_owner_turn=[&](const auto&,const auto&,uint64_t,std::string&){if(++n==3)reader_known=false;return true;};
  failed("trusted reader unknown after LAST callback rejected");reader_known=true;
  n=0;boundary=base;boundary.verify_owner_turn=[&](const auto&,const auto&,uint64_t,std::string&){if(++n==3)metadata.packet_boundary=false;return true;};
  failed("packet phase revoked at FINAL rejected");metadata.packet_boundary=true;
  n=0;boundary=base;boundary.verify_owner_turn=[&](const auto&,const auto&,uint64_t,std::string&){if(++n==3)check(core.charge(1)==emucap_rpcs3::DeterministicScheduler::Tick::running,"actual Core tick/sequence advances at FINAL");return true;};
  failed("actual tick/sequence changed by LAST true callback rejected");
  n=0;boundary=base;boundary.verify_owner_turn=[&](const auto&,const auto&,uint64_t,std::string&){if(++n==3)rsx::fixture_renderer=nullptr;return true;};
  failed("direct owner identity revoked at FINAL rejected");rsx::fixture_renderer=owner.get();
  boundary=base;check(f::capture(*owner,boundary,out,error)&&out==baseline,"all fields/proof restored repeat exact snapshot");
  // P1: genuine Core delegation released by the FINAL producer callback while
  // renderer/current CPU/FIFO pointers stay EXACTLY the same; returning true
  // cannot bless publication. Must consult trusted actual Core AFTER callback.
  n=0;boundary.verify_owner_turn=[&](const auto&,const auto&,uint64_t,std::string&){if(++n==3)check(core.leave_device_delegate(1,event),"actual Core release at FINAL");return true;};
  failed("LAST true callback releasing actual Core rejected with unchanged identities");
  check(n==3&&!core.is_owner(1)&&rsx::get_current_renderer()==owner.get()&&get_current_cpu_thread()==owner.get(),"P1 has real lost ownership and unchanged native identity controls");
  cpu_thread::emucap_fifo_fixture_bind(nullptr);rsx::fixture_renderer=nullptr;
}
int main(int argc,char** argv){
  check(sizeof(rsx::FIFO::FIFO_control)==1088&&alignof(rsx::FIFO::FIFO_control)==64,"actual FIFO layout/alignment unchanged");
  check(core.reserve(1)&&core.start()&&core.enter(1),"actual Core source owner");
  check(core.set_device_event(1,{2,3,1})&&core.charge(1)==emucap_rpcs3::DeterministicScheduler::Tick::running,"actual logical device boundary");
  std::vector<emucap_rpcs3::DeterministicScheduler::DeviceEvent> events;
  check(core.drain_device_events(1,events)&&events.size()==1,"actual Core event delivery");event=events.front();
  check(core.delegate_device_event(1,event),"actual Core delegation");
  std::thread worker([&]{check(core.enter_device_delegate(1,event),"actual worker becomes delegate");exercise(argc>1?argv[1]:"normal");if(core.is_owner(1))check(core.leave_device_delegate(1,event),"worker returns actual Core");});worker.join();
  check(core.complete_device_event(1,event),"original source completes actual device transaction");
  std::cout<<"rpcs3_fifo_state "<<(argc>1?argv[1]:"normal")<<": "<<checks<<" checks PASS; controlled renderer/CPU, actual FIFO/control/map fields + Core delegate (NOT LIVE RSX)\n";
}
