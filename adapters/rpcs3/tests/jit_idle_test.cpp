// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_jit_idle.h"
#include "emucap_rpcs3.h"
#include <cstdlib>
#include <iostream>
namespace j=emucap_rpcs3::jit_idle;
namespace {unsigned checks=0;emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}
void destroy_a(void*) noexcept{}void destroy_m(void*) noexcept{}
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
#ifdef EMUCAP_JIT_IDLE_NATIVE_TEST
namespace logs {registerer::registerer(channel&) {}}
namespace fmt {[[noreturn]]void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}[[noreturn]]void raw_range_error(std::source_location,usz,usz){std::abort();}}
namespace utils {u64 _get_main_tid(){return static_cast<u64>(getpid());}u32 get_thread_count(){return fixture_hardware_threads;}}
void atomic_wait_engine::notify_one(const void*){check(false,"unexpected native OS wait notification");}
// Exact real LLVM type; its unsupported backend action must never execute.
jit_compiler& jit_compiler::operator=(thread_state) noexcept {::check(false,"unsupported native compiler action executed");return *this;}
thread_local std::string_view g_tls_serialize_name;
stx::manual_typemap<void,0x20'00000,128> g_fixed_typemap;
namespace stx {u16 serial_breathe_and_tag(utils::serial&,std::string_view,bool){std::abort();}}
int main(int argc,char** argv){
  g_fxo->reset();
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;const auto generation=pause.request_pause();
  check(pause.wait_until_quiescent(generation),"actual native frozen generation");
  j::FrozenBoundary b{generation,true,true,true};j::State absent,baseline,out;std::string error;
  check(j::capture(b,absent,error),"actual absence without constructing either native FXO");
  check(!g_fxo->is_init<jit_core_allocator>()&&!g_fxo->is_init<jit_module_manager>(),"capture did not demand native constructors");
  auto* allocator=g_fxo->init<jit_core_allocator>();auto* manager=g_fxo->init<jit_module_manager>();
  check(allocator&&manager,"fixture explicitly constructs actual native objects");
  if(!j::capture(b,baseline,error)){std::cerr<<error<<'\n';check(false,"exact native constructor/const descriptor provenance");}
  check(baseline!=absent,"initialized idle families distinct from absence");
  fixture_hardware_threads=12;jit_core_allocator alternate;
  check(allocator->thread_count==4&&alternate.thread_count==12&&allocator->sem.get()==4&&alternate.sem.get()==12,"actual constructor hardware counts and permits deliberately differ");
  {
    std::array<std::shared_lock<shared_mutex>,256> locks;
    j::View view;view.current_static=true;view.allocator_present=view.manager_present=true;
    view.allocator=&alternate;view.manager=manager;
    view.allocator_id=j::native_identity<jit_core_allocator>();view.manager_id=j::native_identity<jit_module_manager>();
    for(std::size_t i=0;i<256;++i){locks[i]=std::shared_lock<shared_mutex>(manager->buckets[i].mutex,std::try_to_lock);check(locks[i].owns_lock(),"all genuine native bucket mutexes acquired");view.bucket_sizes.push_back(std::as_const(manager->buckets[i]).map.size());}
    check(j::project(view,b,out,error)&&out==baseline,"hardware count/semaphore values and owner relocation are not guest state");
  }
  auto& map=manager->buckets[255].map;
  auto at=map.emplace("opaque native pointer/cache key",jit_module{}).first;
  out=baseline;check(!j::capture(b,out,error)&&out==baseline&&map.size()==1,"actual last map entry rejects before code/key projection");
  at->second.symbol_resolvers.push_back(nullptr);at->second.pjit.emplace_back();at->second.init=true;
  check(!j::capture(b,out,error)&&out==baseline&&at->second.symbol_resolvers.size()==1&&at->second.pjit.size()==1,"opaque resolver/compiler ownership is neither traversed nor destroyed");
  map.clear();
  check(manager->buckets[255].mutex.try_lock(),"genuine final bucket writer lock acquired without wait");
  check(!j::capture(b,out,error)&&out==baseline,"actual native mutex contention rejects atomically");manager->buckets[255].mutex.unlock();
  check(manager->buckets[0].mutex.try_lock(),"failed capture released all preceding real read locks");manager->buckets[0].mutex.unlock();
  check(j::capture(b,out,error)&&out==baseline&&allocator->sem.get()==4,"native state and permits unconsumed after failed capture");
  check(!j::capture({generation,true,false,true},out,error)&&out==baseline,"native generation does not replace external loader/compiler lifetime lease");
  check(!j::capture({generation,true,true,false},out,error)&&out==baseline,"static-from-birth provenance cannot default true");
  const std::string mode=argc>1?argv[1]:"consumer";
  if(mode=="consumer"){
    static_cast<void>(j::compiler_access(*allocator));
    check(!j::capture(b,out,error)&&out==baseline,"actual allocator consumer bridge permanently disqualifies idle state");
  }else if(mode=="scan"){
    {j::ActivityScope scope(j::Activity::scan);check(!j::capture(b,out,error)&&out==baseline,"active scan scope cannot be hidden by pause");}
    check(!j::capture(b,out,error)&&out==baseline,"finished compiler scan remains ineligible");
  }else if(mode=="teardown"){
    manager->operator=(thread_state::destroying_context);
    check(!j::capture(b,out,error)&&out==baseline,"actual native manager lifecycle callback invalidates before empty-map teardown");
  }else if(mode=="birth"){
    g_cfg.core.ppu_decoder=ppu_decoder_type::llvm;jit_core_allocator wrong_birth;g_cfg.core.ppu_decoder=ppu_decoder_type::_static;
    check(!j::eligible(j::Family::allocator,&wrong_birth,j::native_identity<jit_core_allocator>(),error),"real nonstatic constructor cannot be repaired by current static decoder");
    b.static_profile_since_birth=false;
    check(!j::capture(b,out,error)&&out==baseline,"caller must revoke lifetime proof after any decoder transition");
  }else check(false,"unknown native fixture mode");
  check(pause.resume(generation),"resume actual generation");
  check(!j::capture(b,out,error)&&out==baseline,"resumed native capture rejects atomically");
  g_fxo->clear();
  std::cout<<"rpcs3_jit_idle native "<<mode<<": "<<checks<<" checks PASS (256 actual locks included)\n";
}
#else
int main(){
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;const auto generation=pause.request_pause();
  check(pause.wait_until_quiescent(generation),"actual frozen generation");
  j::FrozenBoundary b{generation,true,true,true};j::View view;view.current_static=true;j::State absent,baseline,out;std::string error;
  check(j::project(view,b,absent,error),"verified absent families under actual external lifetime proof");
  int owners[3],descriptors[4];
  const j::Identities allocator{{{"jit_core_allocator",descriptors,destroy_a},{"jit_core_allocator",descriptors+1,destroy_a}}};
  const j::Identities manager{{{"(anonymous namespace)::jit_module_manager",descriptors+2,destroy_m},{"(anonymous namespace)::jit_module_manager",descriptors+3,destroy_m}}};
  check(j::born(j::Family::allocator,owners,true,allocator,error)&&j::born(j::Family::manager,owners+1,true,manager,error),"typed static constructor births");
  view.allocator_present=view.manager_present=true;view.allocator=owners;view.manager=owners+1;view.allocator_id=allocator;view.manager_id=manager;view.bucket_sizes.resize(256);
  check(j::project(view,b,baseline,error)&&baseline!=absent,"both native initialized idle presences retained");
  check(j::project(view,b,out,error)&&out==baseline,"idle receipt repeat stable");
  auto reject=[&](const j::View& v,const j::FrozenBoundary& boundary,const char* why){out=baseline;check(!j::project(v,boundary,out,error)&&out==baseline&&!error.empty(),why);};
  reject(view,{generation,true,false,true},"generic ACK cannot replace loader/compiler lifetime lease");
  reject(view,{generation,true,true,false},"current static does not prove from-birth profile");
  reject(view,{generation,false,true,true},"full writer exclusion required");
  reject(view,{generation+1,true,true,true},"actual current coordinator generation required");
  auto bad=view;bad.current_static=false;reject(bad,b,"current decoder transition rejects");
  bad=view;bad.bucket_sizes.back()=1;reject(bad,b,"last of256 maps cannot hide an entry");
  bad=view;bad.bucket_sizes.resize(255);reject(bad,b,"partial map inventory rejects");
  bad=view;bad.manager=owners+2;reject(bad,b,"unknown actual object cannot borrow constructor provenance");
  bad=view;bad.manager_id[0].destroy=destroy_a;reject(bad,b,"wrong native destructor identity rejects");
  bad=view;bad.manager_id[0].name="jit_module_manager";reject(bad,b,"exact native fullname required");
  check(j::born(j::Family::allocator,owners+2,false,allocator,error),"nonstatic native birth recorded without native API change");
  bad=view;bad.allocator=owners+2;reject(bad,b,"switching back to static cannot repair nonstatic birth");
  j::retired(j::Family::allocator,owners+2);
  bad=view;bad.allocator=owners+2;reject(bad,b,"retired object cannot use stale birth");
  {j::ActivityScope scope(j::Activity::scan);reject(view,b,"active scan makes idle-only projection unsupported");}
  reject(view,b,"finished producer does not erase forbidden lifetime history");
  check(pause.resume(generation),"resume actual generation");
  reject(view,b,"resumed boundary rejects");
  std::cout<<"rpcs3_jit_idle: "<<checks<<" checks PASS\n";
}
#endif
