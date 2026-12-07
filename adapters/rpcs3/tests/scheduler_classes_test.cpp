#include "scheduler.h"
#include <cstdlib>
#include <cstdio>
#include <thread>
#include <vector>
using S=emucap_rpcs3::DeterministicScheduler;
void check(bool v,const char*s){if(!v){std::fprintf(stderr,"%s\n",s);std::abort();}}
std::vector<uint64_t>run(bool reverse){
 S s(1);check(s.reserve(1)&&s.reserve(2)&&s.reserve(3),"PPU reserve");
 check(s.reserve(10,1001,true,S::ActorClass::spu)&&s.reserve(11,1001,true,S::ActorClass::spu),"SPU reserve");
 check(s.native_run_queue({1,2,3})&&s.native_spu_run_queue({10,11}),"separate eligible windows");
 check(s.requires_handoff(3)&&!s.requires_handoff(10),"SPU not constrained by two PPE slots");
 check(s.start(),"start");
 std::vector<uint64_t>trace;
 auto worker=[&](uint64_t id){check(s.enter(id),"enter");for(unsigned n=0;n<2;++n){trace.push_back(id);check(s.step(id),"instruction");}check(s.finish(id),"finish");};
 std::vector<std::thread>threads;std::vector<uint64_t>order=reverse?std::vector<uint64_t>{11,10,2,1}:std::vector<uint64_t>{1,2,10,11};
 for(auto id:order)threads.emplace_back(worker,id);
 for(auto&t:threads)t.join();
 check(s.now()==8,"one logical tick per actual instruction");
 check(trace==std::vector<uint64_t>({1,10,2,11,1,10,2,11}),"fair stable per-class/native order");
 return trace;
}
int main(){
 check(run(false)==run(true),"host launch order independent");
 {S s;check(s.reserve(1)&&s.reserve(10,1,true,S::ActorClass::spu),"reserve mixed");
  check(!s.native_run_queue({1,10}),"SPU must not enter PPE native window");}
 {S s;check(s.reserve(1)&&s.reserve(10,1,true,S::ActorClass::spu),"reserve");
  check(!s.native_spu_run_queue({1}),"PPU must not enter SPU native window");}
 {S s;check(s.reserve(10,1,true,S::ActorClass::spu),"SPU reserve");
  check(s.requires_handoff(10),"SPU has no runnable grant before native eligibility");
  check(!s.native_spu_run_queue({10,10}),"duplicate SPU native grant rejected");}
 {
  S s(1);check(s.reserve(1)&&s.reserve(10,1001,false,S::ActorClass::spu)&&s.native_run_queue({1})&&s.start(),"restart setup");
  std::thread child([&]{
   for(unsigned n=0;n<2;++n){
    check(s.enter(10),"same physical SPU reenters after Native group restart");
    check(s.charge(10)==S::Tick::handoff,"one SPU instruction charge");
    check(s.stop_spu(10),"Native cpu_return completed then dormancy");
   }
  });
  check(s.enter(1),"PPU creator owns turn");
  check(s.ready_spu(10)&&s.step(1),"first Native start");
  check(s.ready_spu(10)&&s.step(1),"second Native start reuses SPU identity");
  check(s.now()==4,"two PPU and two SPU instructions exactly");
  check(s.retire_inactive_spu(10),"creator may retire actual dormant SPU before Native destroy");
  check(s.finish(1),"PPU finished");child.join();
 }
 std::puts("scheduler_classes: mixed trace8ticks, host reversal, PPE cap, typed/duplicate admission PASS");
}
