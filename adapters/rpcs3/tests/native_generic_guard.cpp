#include "scheduler.h"
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <stdexcept>
using Scheduler=emucap_rpcs3::DeterministicScheduler;
enum class thread_class:uint32_t {ppu=1,spu=2,rsx=0x55};
struct cpu_thread {uint32_t id;thread_class get_class()const{return static_cast<thread_class>(id>>24);}};
namespace emucap_rpcs3::native_scheduler {
Scheduler*actual=nullptr;
bool physical_owner(uint64_t id){return actual&&actual->is_owner(id);}
}
namespace emucap_rpcs3::native_boundary {
// ACTUAL_SOURCE_GUARD
}
void check(bool value,const char*why){if(!value)throw std::runtime_error(why);}
int main(){
 try{
  namespace n=emucap_rpcs3;
  constexpr uint32_t p=0x01000001,sp=0x02000001,unknown=0x55000001;
  Scheduler s(1);n::native_scheduler::actual=&s;
  check(s.reserve(p)&&s.reserve(sp,1,true,Scheduler::ActorClass::spu)&&s.native_run_queue({p})&&s.native_spu_run_queue({sp})&&s.start()&&s.enter(p),"actual Core setup");
  cpu_thread ppu{p},spu{sp};std::string error;
  check(n::native_boundary::supported_source(ppu,error),"PPU source remains supported");
  check(!n::native_boundary::supported_source(spu,error),"SPU cannot borrow other actor token");
  check(s.charge(p)==Scheduler::Tick::handoff&&s.begin_handoff(p)&&s.enter(sp),"actual SPU owner");
  check(n::native_boundary::supported_source(spu,error),"SPU source owns actual physical token");
  bool accepted=true;std::thread foreign([&]{std::string why;accepted=n::native_boundary::supported_source(spu,why);});foreign.join();
  check(!accepted,"foreign physical thread rejected despite matching CPU ID");
  s.cancel();check(!n::native_boundary::supported_source(spu,error),"cancelled token rejected");
  Scheduler wrong;n::native_scheduler::actual=&wrong;
  check(wrong.reserve(unknown)&&wrong.native_run_queue({unknown})&&wrong.start()&&wrong.enter(unknown),"unknown logical ID owned");
  cpu_thread bad{unknown};check(!n::native_boundary::supported_source(bad,error),"RSX/non-CPU cannot use generic CPU API");
  std::cout<<"generic source guard: actual Core PPU/SPU/foreign/cancel/kind checks PASS\n";
 }catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 1;}
}
