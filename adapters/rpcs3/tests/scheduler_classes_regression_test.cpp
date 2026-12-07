#include "scheduler.h"
#include <cstdlib>
#include <cstdio>
#include <string>
#include <stdexcept>
#include <thread>
#include <vector>
using S=emucap_rpcs3::DeterministicScheduler;
void check(bool v,const char*s){if(!v){std::fprintf(stderr,"%s\n",s);throw std::runtime_error(s);}}
struct Cleanup {S&s;std::vector<std::thread>&threads;~Cleanup(){s.cancel();for(auto&t:threads)if(t.joinable())t.join();}};
uint64_t word(S&s,const std::string&key){for(const auto&w:s.semantic_words())if(w.first==key)return w.second;std::abort();}
void fair(){
 S s(1);check(s.reserve(1),"reserve PPU");
 std::vector<uint64_t>ids;for(uint64_t id=10;id<16;++id){ids.push_back(id);check(s.reserve(id,1001,true,S::ActorClass::spu),"reserve six SPUs");}
 check(s.native_run_queue({1})&&s.native_spu_run_queue(ids)&&s.start(),"setup windows");
 std::vector<uint64_t>trace;std::vector<std::thread>threads;Cleanup cleanup{s,threads};
 auto worker=[&](uint64_t id,unsigned count){if(!s.enter(id))return;for(unsigned n=0;n<count;++n){trace.push_back(id);if(!s.step(id))return;}if(!s.finish(id))s.cancel();};
 threads.emplace_back(worker,1,12);for(auto id:ids)threads.emplace_back(worker,id,2);
 for(auto&t:threads)t.join();
 std::vector<uint64_t>expected;for(unsigned repeat=0;repeat<2;++repeat)for(auto id:ids){expected.push_back(1);expected.push_back(id);}
 check(trace==expected,"six-SPU circular successor fairness");
 S p(1);for(uint64_t id=1;id<=3;++id)check(p.reserve(id),"reserve three PPUs");
 check(p.reserve(10,1001,true,S::ActorClass::spu)&&p.native_spu_run_queue({10})&&p.start(),"PPU no Native window setup");
 trace.clear();threads.clear();Cleanup cleanup2{p,threads};
 auto worker2=[&](uint64_t id,unsigned count){if(!p.enter(id))return;for(unsigned n=0;n<count;++n){trace.push_back(id);if(!p.step(id))return;}if(!p.finish(id))p.cancel();};
 for(uint64_t id=1;id<=3;++id)threads.emplace_back(worker2,id,2);threads.emplace_back(worker2,10,6);
 for(auto&t:threads)t.join();expected.clear();for(unsigned repeat=0;repeat<2;++repeat)for(uint64_t id=1;id<=3;++id){expected.push_back(id);expected.push_back(10);}
 check(trace==expected,"three-PPU circular successor fairness without physical window");
}
void membership(){
 S s(1);check(s.reserve(1)&&s.reserve(10,1001,false,S::ActorClass::spu),"reserve");
 check(s.native_run_queue({1})&&s.native_spu_run_queue({10})&&s.start()&&s.enter(1),"published dormant SPU");
 check(s.ready_spu(10),"activate previously published Native SPU");
 check(word(s,"scheduler.spu_window.count")==1,"ready_spu must not duplicate already published dormant actor");
 s.cancel();
}
void reorder(){
 S s(1);check(s.reserve(1),"reserve");for(uint64_t id=10;id<13;++id)check(s.reserve(id,1001,true,S::ActorClass::spu),"SPU");
 check(s.native_run_queue({1})&&s.native_spu_run_queue({10,11,12})&&s.start(),"setup");
 std::vector<uint64_t>trace;std::vector<std::thread>threads;Cleanup cleanup{s,threads};
 for(uint64_t id=10;id<13;++id)threads.emplace_back([&,id]{if(!s.enter(id))return;trace.push_back(id);if(s.charge(id)!=S::Tick::handoff||!s.finish(id))s.cancel();});
 check(s.enter(1)&&s.step(1),"first child");
 check(s.native_spu_run_queue({12,10,11})&&s.step(1),"reordered native list");
 check(trace==std::vector<uint64_t>({10,11}),"reordered successor must run11 before removing it");
 check(s.native_spu_run_queue({12})&&s.step(1),"removed old cursor");
 check(s.finish(1),"finish parent");for(auto&t:threads)t.join();
 check(trace==std::vector<uint64_t>({10,11,12}),"successor follows reordered list and wraps on removed cursor");
}
void joins(){
 S s(1);check(s.reserve(1)&&s.reserve(2)&&s.reserve(10,1,false,S::ActorClass::spu)&&s.start()&&s.enter(1),"setup join");
 check(s.charge(1)==S::Tick::handoff&&s.begin_handoff(1)&&s.enter(2),"joiner turn");
 check(s.prepare_join(2,10)&&s.commit_wait(2)&&s.enter(1),"joiner blocked on SPU");
 check(s.retire_inactive_spu(10),"creator destroys dormant Native SPU");
 check(word(s,"scheduler.actor.2.phase")==1&&word(s,"scheduler.actor.2.join_target")==0,"SPU retirement must release logical joiner exactly like finish");
 s.cancel();
}
void stop_pending(){
 {S s;check(s.reserve(10,1,false,S::ActorClass::spu)&&s.ready_spu(10)&&s.start()&&s.enter(10),"SPU owner");
 check(s.prepare_wait(10),"Native wait transaction");
 check(!s.stop_spu(10),"stop must reject uncommitted Native wait transaction");}
 {S s;check(s.reserve(10,1,false,S::ActorClass::spu)&&s.ready_spu(10)&&s.start()&&s.enter(10),"SPU owner2");
 check(s.set_device_event(10,{4,1,0}),"due device");
 std::vector<S::DeviceEvent>events;check(s.drain_device_events(10,events)&&!events.empty(),"real delivering device transaction");
 check(!s.stop_spu(10),"stop must reject pending DMA/delegated delivery before completion");}
 {S s;check(s.reserve(10,1,false,S::ActorClass::spu)&&s.ready_spu(10)&&s.start()&&s.enter(10),"delegate source");
 check(s.set_device_event(10,{4,2,0}),"delegate event");
 std::vector<S::DeviceEvent>events;check(s.drain_device_events(10,events)&&s.delegate_device_event(10,events.front()),"delegate setup");
 bool entered=false,stopped=true;
 std::thread callback([&]{entered=s.enter_device_delegate(10,events.front());if(entered)stopped=s.stop_spu(10);});
 callback.join();check(entered&&!stopped,"actual delegated callback cannot stop its source before delivery completion");}
 {S s;check(s.reserve(1)&&s.reserve(10,1,false,S::ActorClass::spu)&&s.start()&&s.enter(1),"PPU owner");
 check(!s.stop_spu(10),"foreign physical/causal owner cannot stop SPU");}
}
int main(int argc,char**argv){
 try {
 check(argc==2,"case argument");std::string mode=argv[1];
 if(mode=="fair")fair();else if(mode=="membership")membership();else if(mode=="reorder")reorder();else if(mode=="join")joins();else if(mode=="stop")stop_pending();else std::abort();
 std::printf("scheduler class regression %s PASS\n",mode.c_str());
 }catch(const std::exception&e){std::fprintf(stderr,"FAIL: %s\n",e.what());return 1;}
}
