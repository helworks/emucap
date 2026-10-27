// SPDX-License-Identifier: GPL-2.0-or-later
// Included after exact native definitions, actual container constructor and
// the three emitted EOF reader/descriptor registrations.
#include "emucap_rpcs3_lifecycle_state.h"
#include "emucap_rpcs3.h"
#include "util/sysinfo.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <shared_mutex>
#include <unistd.h>
namespace l=emucap_rpcs3::lifecycle_state;
namespace {
unsigned checks=0,resume_after_queries=0;
std::uint64_t resume_generation=0;
emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why) {++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}
std::uint64_t value(const l::State& state,const std::string& key) {
  const auto it=std::find_if(state.words.begin(),state.words.end(),[&](const auto& w){return w.first==key;});
  check(it!=state.words.end(),key.c_str());return it->second;
}
template<class Native> l::Entry entry(const Native* object,bool dynamic=false) {
  const auto* descriptor=g_fxo->emucap_idm_descriptor<Native>(dynamic);
  return {g_fxo->get_name<Native>(),descriptor,descriptor->destroy,object};
}
void wrong_destroy(void*) noexcept {check(false,"native destroy callback must never run");}
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator() {
  if(coordinator&&resume_after_queries&&--resume_after_queries==0)coordinator->resume(resume_generation);
  return coordinator;
}
namespace logs {registerer::registerer(channel&) {}}
namespace utils {u64 _get_main_tid(){return static_cast<u64>(getpid());}}
namespace fmt {[[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}}
void atomic_wait_engine::notify_one(const void*) {check(false,"unexpected native OS notification");}
thread_local std::string_view g_tls_serialize_name;
stx::manual_typemap<void,0x20'00000,128> g_fixed_typemap;
namespace stx {u16 serial_breathe_and_tag(utils::serial&,std::string_view,bool){std::abort();}}
namespace id_manager {thread_local u32 g_id=0;shared_mutex g_mutex;}

int main() {
  check(!g_fxo->is_init(),"native FXO constructors have not run");
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;
  const auto generation=pause.request_pause();check(pause.wait_until_quiescent(generation),"real frozen generation");
  l::FrozenBoundary boundary{generation,true,true,true};
  std::shared_lock native_idm_lease(id_manager::g_mutex,std::try_to_lock);
  check(native_idm_lease.owns_lock(),"caller retains actual borrowed native IDM read lease");
  l::VerifyDependencies verify=[&](l::Family family,bool,std::uint64_t gen,std::string& error) {
    if(gen!=boundary.generation||!pause.is_quiescent(gen)||family<l::Family::save_lv2_tag||family>l::Family::default_sys_fs_container){
      error="unknown fixture runtime/profile/cache/live-actor dependency";return false;
    }
    return true;
  };
  l::State absent,baseline,out;std::string error="stale error";
  if(std::getenv("EMUCAP_TEST_MISSING_LIFECYCLE_PROVIDERS")) {
    out.words={{"sentinel",17}};
    check(!l::capture(boundary,{},verify,out,error)&&error.find("missing compiled exact native lifecycle reader")!=std::string::npos&&
          out.words==l::Words{{"sentinel",17}},"no compiled typed readers means explicit failure even for absence");
    check(!g_fxo->is_init(),"missing-provider failure never initializes FXO");
    std::cout<<"rpcs3_lifecycle_missing_providers: "<<checks<<" checks PASS\n";return 0;
  }
  check(l::capture(boundary,{},verify,absent,error)&&error.empty(),"actual uninitialized native census has three verified absences");
  check(value(absent,"save_lv2_tag.present")==0&&value(absent,"raw_spu_cleanup.present")==0&&
        value(absent,"default_sys_fs_container.present")==0,"all three typed presence records");
  save_lv2_tag tag;tag.loaded=true;
  default_sys_fs_container fs;
  id_manager::g_id=0x3f000001;lv2_memory_container memory1(0x400000,true);
  id_manager::g_id=0x3f000002;lv2_memory_container memory2(0x800000,true);
  std::vector<l::ContainerRef> refs{{&memory1,0x3f000001},{&memory2,0x3f000002}};
  fs.id=0x3f000001;fs.cap=0x81000000;fs.used=0xf0000001;
  // Raw marker is fieldless: its address is an opaque initialized-census token
  // in this fixture. Never construct it or execute its native destructor.
  static_assert(std::is_empty_v<raw_spu_cleanup>);
  alignas(raw_spu_cleanup) std::byte raw_token[sizeof(raw_spu_cleanup)]{},moved_raw_token[sizeof(raw_spu_cleanup)]{};
  auto raw=entry(reinterpret_cast<const raw_spu_cleanup*>(raw_token));
  std::vector<l::Entry> entries{entry(&tag),raw,entry(&fs)};
  auto capture=[&](l::State& state){return l::capture_entries(entries,boundary,refs,verify,state,error);};
  check(capture(baseline),"actual typed descriptor identities admit exactly the three native families");
  check(value(baseline,"save_lv2_tag.loaded")==1,"actual loaded atomic tail flag retained");
  check(value(baseline,"save_lv2_tag.saved")==0&&value(baseline,"default_sys_fs_container.id")==0x3f000001&&
        value(baseline,"default_sys_fs_container.cap")==0x81000000&&
        value(baseline,"default_sys_fs_container.used")==0xf0000001,"all native scalars retain complete bits without normalization");
  check(value(baseline,"raw_spu_cleanup.present")==1&&baseline!=absent,"empty native marker still has exact typed presence");
  check(capture(out)&&out==baseline,"repeat pure lifecycle snapshot");
  tag.saved=true;check(capture(out)&&out!=baseline,"saved atomic flag retained");tag.saved=false;
  tag.loaded=false;check(capture(out)&&out!=baseline,"loaded atomic flag retained");tag.loaded=true;
  fs.id=0x3f000002;check(capture(out)&&out!=baseline,"default native container logical ID retained");fs.id=0x3f000001;
  fs.cap^=0x80000000;check(capture(out)&&out!=baseline,"full capacity retained");fs.cap^=0x80000000;
  fs.used^=0x80000000;check(capture(out)&&out!=baseline,"full used count retained even above cap");fs.used^=0x80000000;
  fs.id=0;check(capture(out)&&out!=baseline&&value(out,"default_sys_fs_container.cap")==0x81000000,
        "native unset ID does not erase cap or used fields");fs.id=0x3f000001;
  for(std::size_t i=0;i<3;++i) {
    const auto saved=entries;entries.erase(entries.begin()+i);
    check(capture(out)&&out!=baseline,"each native family absence differs from presence");entries=saved;
  }
  save_lv2_tag moved_tag;moved_tag.loaded=true;
  default_sys_fs_container moved_fs;moved_fs.id=fs.id;moved_fs.cap=fs.cap;moved_fs.used=fs.used;
  entries={entry(&moved_fs,true),entry(reinterpret_cast<const raw_spu_cleanup*>(moved_raw_token),true),entry(&moved_tag,true)};
  std::reverse(refs.begin(),refs.end());
  check(capture(out)&&out==baseline,"native relocation, census/reference order and both exact descriptor forms are stable");
  entries={entry(&tag),raw,entry(&fs)};out=baseline;
  auto rejected=[&](bool ok,const char* why){check(!ok&&!error.empty()&&out==baseline,why);};
  auto invalid=entries;
  entries[1].descriptor=entries[0].descriptor;
  rejected(capture(out),"name-only empty marker admission rejected before cast");entries=invalid;
  entries[1].destroy=&wrong_destroy;
  rejected(capture(out),"wrong native destroy identity rejected without invocation");entries=invalid;
  entries[1].object=nullptr;
  rejected(capture(out),"null initialized native marker rejected");entries=invalid;
  entries.push_back(entries[1]);rejected(capture(out),"duplicate initialized lifecycle family rejected");entries=invalid;
  entries[1].native_name="not_a_lifecycle_type";
  rejected(capture(out),"unknown native family rejected");entries=invalid;
  entries[1].object=entries[0].object;
  rejected(capture(out),"one native object cannot alias two lifecycle families");entries=invalid;
  fs.id=0x3f00ffff;rejected(capture(out),"unchecked unknown native container ID fails atomically");fs.id=0x3f000001;
  fs.id=0xffffffff;rejected(capture(out),"invalid native IDM container sentinel is not silently resolved");fs.id=0x3f000001;
  rejected(l::capture_entries(entries,boundary,{},verify,out,error),"missing borrowed container reference rejected");
  refs.push_back(refs.front());rejected(capture(out),"duplicate native container reference rejected");refs.pop_back();
  refs.push_back({refs.front().object,0x3f00ffff});rejected(capture(out),"aliased native container address rejected");refs.pop_back();
  refs.push_back({nullptr,0x3f00ffff});rejected(capture(out),"null borrowed native reference rejected");refs.pop_back();
  const auto saved_ref=refs.front();refs.front().guest_id=0x3f00ffff;
  rejected(capture(out),"actual native container ID mismatch rejected");refs.front()=saved_ref;
  check(fs.mutex.try_lock(),"hold genuine default container writer lock");
  rejected(capture(out),"native try-read-lock failure preserves entire bundle output");fs.mutex.unlock();
  check(fs.mutex.try_lock_shared(),"hold existing native container reader");
  check(capture(out)&&out==baseline,"default container capture acquires a genuine shared read lock");fs.mutex.unlock_shared();
  check(fs.mutex.try_lock(),"native default mutex released after snapshot");fs.mutex.unlock();
  spu_thread::g_raw_spu_ctr=1;
  rejected(capture(out),"nonzero actual raw-SPU count is an explicit blocker");spu_thread::g_raw_spu_ctr=0;
  for(auto& slot:spu_thread::g_raw_spu_id) {
    slot=0x02000001;rejected(capture(out),"every actual raw-SPU slot must be verified empty");slot=0;
  }
  entries.erase(entries.begin()+1);spu_thread::g_raw_spu_id[4]=0x02000001;
  rejected(capture(out),"marker absence cannot hide nonempty native raw-SPU dependency");
  spu_thread::g_raw_spu_id[4]=0;entries=invalid;
  rejected(l::capture_entries(entries,boundary,refs,{},out,error),"missing profile/cache/live-actor dependency proof rejects");
  l::VerifyDependencies unknown=[](l::Family,bool,std::uint64_t,std::string&){return false;};
  rejected(l::capture_entries(entries,boundary,refs,unknown,out,error),"unknown actual runtime dependencies reject explicitly");
  for(auto family:{l::Family::save_lv2_tag,l::Family::raw_spu_cleanup,l::Family::default_sys_fs_container}) {
    l::VerifyDependencies blocked=[&,family](l::Family current,bool present,std::uint64_t gen,std::string& why){
      if(current==family){why="uncovered actual runtime/cache/actor dependency";return false;}
      return verify(current,present,gen,why);
    };
    rejected(l::capture_entries(entries,boundary,refs,blocked,out,error),"each lifecycle family requires independent dependency proof");
  }
  auto bad_boundary=boundary;bad_boundary.all_writers_excluded=false;
  rejected(l::capture_entries(entries,bad_boundary,refs,verify,out,error),"all native writers must be excluded");
  bad_boundary=boundary;bad_boundary.idm_read_locked=false;
  rejected(l::capture_entries(entries,bad_boundary,refs,verify,out,error),"existing native IDM lease required");
  bad_boundary=boundary;bad_boundary.fxo_cpu_loader_lifetimes_pinned=false;
  rejected(l::capture_entries(entries,bad_boundary,refs,verify,out,error),"FXO/CPU/loader lifetimes required");
  bad_boundary=boundary;bad_boundary.generation=0;
  rejected(l::capture_entries(entries,bad_boundary,refs,verify,out,error),"zero generation rejected");
  bad_boundary=boundary;++bad_boundary.generation;
  rejected(l::capture_entries(entries,bad_boundary,refs,verify,out,error),"invented actual generation rejected");
  l::VerifyDependencies profile_only=[](l::Family,bool,std::uint64_t,std::string&){return true;};
  rejected(l::capture_entries(entries,bad_boundary,refs,profile_only,out,error),"helper checks actual generation independently of caller profile predicate");
  coordinator=nullptr;rejected(capture(out),"missing coordinator rejected");coordinator=&pause;
  check(pause.resume(generation),"resume actual generation");rejected(capture(out),"resumed generation rejected");
  {
    emucap_rpcs3::PauseCoordinator::Actor actor(pause);boundary.generation=pause.request_pause();
    rejected(capture(out),"running actual actor prevents lifecycle snapshot");
    check(actor.begin_safe_wait(),"actual actor enters safe wait");
    check(capture(out)&&out==baseline,"quiescent actual actor permits snapshot");
    check(pause.resume(boundary.generation)&&actor.end_safe_wait(),"actual actor resumes");
  }
  boundary.generation=pause.request_pause();
  l::VerifyDependencies resume_during=[&](l::Family family,bool present,std::uint64_t gen,std::string& why){
    const bool ok=verify(family,present,gen,why);if(family==l::Family::default_sys_fs_container)pause.resume(gen);return ok;
  };
  rejected(l::capture_entries(entries,boundary,refs,resume_during,out,error),"generation invalidated during dependency proof rejects atomically");
  boundary.generation=pause.request_pause();
  check(capture(out)&&out==baseline,"fresh generation does not alter semantic lifecycle witness");
  check(tag.saved.load()==false&&tag.loaded.load()==true&&fs.used==0xf0000001&&spu_thread::g_raw_spu_ctr.load()==0,
        "capture never exchanges flags, cleans raw state or consumes container accounting");
  check(!g_fxo->is_init(),"capture never constructed, saved or destroyed native FXOs");
  check(!id_manager::g_mutex.try_lock(),"capture preserves caller-owned actual IDM read lease");
  pause.cancel();rejected(capture(out),"cancelled actual generation rejected");
  std::cout<<"rpcs3_lifecycle_state: "<<checks<<" checks PASS\n";
}
