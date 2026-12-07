#include "native_spu_opcode_state.h"
#include "scheduler.h"
#include <iostream>
#include <stdexcept>
#include <thread>
namespace emucap_rpcs3::native_scheduler {bool active=true;bool enabled(){return active;}}
void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
int main(){try{
 namespace e=emucap_rpcs3;namespace n=e::native_spu_opcode_state;using C=e::native_spu_execution::Completion;
 e::DeterministicScheduler core(16);
 check(core.reserve(1,1,true,e::DeterministicScheduler::ActorClass::spu)&&core.native_spu_run_queue({1})&&core.start()&&core.enter(1),"actual logical Core setup");
 const auto before=core.position();
 {n::Frame retry(1);n::mark(1,C::retry);check(retry.finish()==C::retry,"retry completion");}
 check(n::depth()==0&&core.position().tick==before.tick&&core.position().sequence==before.sequence&&core.is_owner(1),"retry leaves no pending metadata or charge");
 {n::Frame branch(1);check(branch.finish()==C::completed,"false-return branch completion");check(core.charge(1)==e::DeterministicScheduler::Tick::running,"one real completed branch charge");}
 check(n::depth()==0&&core.now()==before.tick+1&&core.is_owner(1),"branch one tick and same owner");
 {n::Frame outer(1);try{n::Frame inner(1);n::mark(1,C::retry);throw std::runtime_error("Native inner failure");}catch(const std::runtime_error&){}
  check(n::depth()==1,"nested exception restored exact entry depth");n::mark(1,C::completed);check(outer.finish()==C::completed,"outer completion did not consume stale inner frame");}
 check(n::depth()==0,"no leaked outer metadata");
 const auto after=core.position();bool rejected=false;unsigned native_writes=0;
 try{n::Frame outer(1);n::reject_nested_fast_call();++native_writes;}catch(const std::runtime_error&){rejected=true;}
 check(rejected&&native_writes==0&&n::depth()==0&&core.is_owner(1)&&core.position().tick==after.tick&&core.position().sequence==after.sequence,"unbound fast_call rejected before mutation without charge/token release");
 try{n::Frame failed(1);throw std::runtime_error("Native opcode C++ failure");}catch(const std::runtime_error&){}
 check(n::depth()==0&&core.is_owner(1),"Native exception restores pending metadata but retains actual owner for cleanup");
 bool isolated=false;{n::Frame outer(1);std::thread other([&]{n::Frame inner(2);n::mark(2,C::retry);isolated=inner.finish()==C::retry&&n::depth()==0;});other.join();check(isolated&&n::depth()==1,"thread-local frame isolation");}
 check(n::depth()==0,"scope abort unwinds exact outer frame");
 {n::Frame stop(1);n::mark(1,C::completed);check(stop.finish()==C::completed,"actual STOP completion");check(core.charge(1)==e::DeterministicScheduler::Tick::running&&core.is_owner(1),"STOP keeps token until actual Native cleanup");}
 check(n::depth()==0&&core.is_owner(1),"STOP has no outstanding metadata, owner still physical");
 check(core.stop_spu(1)&&!core.is_owner(1),"release only at simulated after-Native-cleanup seam");
 std::cout<<"RAII opcode component: retry/branch/nested exception/fastcall/abort/thread/STOP owner PASS\n";
}catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 1;}}
