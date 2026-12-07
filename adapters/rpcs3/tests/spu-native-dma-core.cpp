#include "scheduler.h"
#include <iostream>
#include <stdexcept>
using S=emucap_rpcs3::DeterministicScheduler;
void check(bool b,const char*w){if(!b)throw std::runtime_error(w);}
void setup(S&s){check(s.reserve(1,1,true,S::ActorClass::spu)&&s.native_spu_run_queue({1})&&s.start()&&s.enter(1),"setup");}
int main(){try{
 {S s;setup(s);check(s.set_device_event(1,{2,90,s.now()}),"foreign due");const auto before=s.semantic_words();
 check(!s.begin_inline_dma5(1,{5,91,s.now()})&&s.semantic_words()==before&&s.is_owner(1),"foreign due/sequence/owner unchanged");
 std::vector<S::DeviceEvent>d;check(s.drain_device_events(1,d)&&d.size()==1&&d[0].domain==2,"only foreign original event");}
 {S s;setup(s);check(s.set_device_event(1,{3,80,s.now()}),"foreign due3");std::vector<S::DeviceEvent>d;check(s.drain_device_events(1,d),"foreign claim");
 const auto before=s.semantic_words();check(!s.begin_inline_dma5(1,{5,81,s.now()})&&s.semantic_words()==before,"foreign inflight unchanged");}
 {S s;setup(s);const auto tick=s.now();check(s.begin_inline_dma5(1,{5,10,tick})&&!s.begin_inline_dma5(1,{5,11,tick}),"own only");
 check(s.complete_device_event(1,{5,10,tick})&&s.is_owner(1)&&s.now()==tick,"completion no tick/dispatch");}
 {S s;setup(s);const auto before=s.semantic_words();check(!s.begin_inline_dma5(1,{4,1,s.now()})&&s.semantic_words()==before,"domain4 rejected intact");}
 std::cout<<"atomic DMA5: foreign due/inflight intact, own event only, no tick/dispatch PASS\n";
}catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 1;}}
