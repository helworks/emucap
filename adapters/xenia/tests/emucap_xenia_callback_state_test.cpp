// Callback semantics must distinguish future guest effects at equal RAM/clock.
#include "../host/emucap_xenia_scheduler.h"
#include <array>
#include <cassert>
#include <iostream>
#include <memory>
using emucap_xenia::Scheduler;
static std::vector<uint64_t> TimerWords(uint64_t native_key,uint32_t target,
    uint32_t routine,uint32_t arg,bool other_timer=false) {
  Scheduler s;
  s.Register(17,0,8,true);s.Register(18,0,8,true);
  s.CreateObject(native_key,Scheduler::ObjectKind::AutoEvent,0);
  s.CreateObject(native_key+64,Scheduler::ObjectKind::AutoEvent,0);
  std::array<uint8_t,64> guest_ram{};const auto unchanged=guest_ram;
  const uint64_t logical=s.LogicalObjectId(native_key+(other_timer?64:0));
  s.Schedule(100,20,[native_key]{(void)native_key;},
      {0x54494d4552000001ull,logical,target,routine,arg});
  assert(s.Now()==0 && guest_ram==unchanged);
  return s.SemanticWords();
}
static void UnmodeledCannotCertify() {
  for(bool publication:{false,true}) {
    Scheduler s;
    if(publication)s.ReservePublication(100);
    else s.Schedule(100,0,[]{},{});
    bool rejected=false;
    try{(void)s.SemanticWords();}catch(const std::logic_error&){rejected=true;}
    assert(rejected);
  }
}
int main() {
  auto first=std::make_unique<std::array<char,128>>();
  auto second=std::make_unique<std::array<char,128>>();
  const auto a=reinterpret_cast<uintptr_t>(first.get());
  const auto b=reinterpret_cast<uintptr_t>(second.get());assert(a!=b);
  const auto baseline=TimerWords(a,17,0x82000000,0x12340000);
  assert(baseline==TimerWords(b,17,0x82000000,0x12340000));
  assert(baseline!=TimerWords(a,18,0x82000000,0x12340000));
  assert(baseline!=TimerWords(a,17,0x82000004,0x12340000));
  assert(baseline!=TimerWords(a,17,0x82000000,0x12340004));
  assert(baseline!=TimerWords(a,17,0x82000000,0x12340000,true));
  UnmodeledCannotCertify();
  Scheduler x,y;
  auto id=x.ReservePublication(100,{0x494f0001,0x1000,8});
  y.ReservePublication(100,{0x494f0001,0x1000,8});
  const auto waiting=x.SemanticWords();assert(waiting==y.SemanticWords());
  x.Publish(id,[]{});assert(x.SemanticWords()==waiting);
  Scheduler different;
  different.ReservePublication(100,{0x494f0001,0x2000,8});
  assert(different.SemanticWords()!=waiting);
  std::cout<<"emucap_xenia_callback_state_test: ok\n";
}
