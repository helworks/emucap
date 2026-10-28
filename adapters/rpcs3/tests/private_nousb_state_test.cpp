#include "private_nousb_state.h"
#include <cstdlib>
#include <iostream>
#include <thread>
namespace n=emucap_rpcs3::private_nousb;
unsigned checks=0;
void check(bool value,const char* why){++checks;if(!value){std::cerr<<why<<'\n';std::exit(1);}}
int main() {
  int fxo=0,other=0,object=0,foreign=0;std::string error;
  const n::BindingV1 binding{&fxo,1,"/generation/bundle","full cfg + full input"};
  n::BirthStateV1 state;
  check(!state.current(binding,&object,error),"no state before sealed birth");
  n::BirthStateV1 valid;
  check(valid.seal(binding,error),"synthetic sealed binding accepted only by state machine, NOT Native proof");
  check(!valid.current(binding,&object,error),"not captured before constructor/worker/join");
  check(valid.construct(binding,&object,error),"one actual object identity binds before resources");
  check(!valid.joined(binding,&object,error),"cannot claim joined before worker return");
  bool returned=false;std::thread worker([&]{returned=valid.worker_returning(&object,error);});worker.join();
  check(returned,"worker return is registered from a distinct thread");
  check(valid.joined(binding,&object,error),"join transition follows real caller join in Native adapter");
  check(valid.current(binding,&object,error),"same epoch/config/FXO/object accepted after join");
  auto changed=binding;changed.fxo=&other;
  check(!valid.current(changed,&object,error),"foreign FXO rejected");
  changed=binding;changed.epoch++;
  check(!valid.current(changed,&object,error),"foreign epoch rejected");
  changed=binding;changed.generation+="x";
  check(!valid.current(changed,&object,error),"foreign generation rejected");
  changed=binding;changed.configuration+="x";
  check(!valid.current(changed,&object,error),"changed configuration rejected");
  check(!valid.current(binding,&foreign,error),"foreign object rejected");
  check(!valid.construct(binding,&object,error),"second construction rejected");
  check(!valid.seal(binding,error),"cannot reseal an existing birth");
  check(valid.current(binding,&object,error),"rejected queries do not replace the actual retained identity");
  check(valid.retire(&object,error),"same object can retire without reading torn-down Native config");
  check(!valid.current(binding,&object,error),"retirement invalidates current receipt");
  check(!valid.retire(&object,error),"duplicate retirement rejected");
  for(unsigned fault=0;fault<4;++fault) {
    n::BirthStateV1 bad;changed=binding;
    if(fault==0)changed.fxo=nullptr;if(fault==1)changed.epoch=0;
    if(fault==2)changed.generation.clear();if(fault==3)changed.configuration.clear();
    check(!bad.seal(changed,error),"missing birth identity/configuration rejected");
  }
  n::BirthStateV1 revoked;check(revoked.seal(binding,error),"revocation fixture seals");
  check(revoked.construct(binding,&object,error),"revocation fixture claims");
  std::thread other_worker([&]{check(revoked.worker_returning(&object,error),"revocation fixture worker return");});other_worker.join();
  check(revoked.joined(binding,&object,error),"revocation fixture joins");revoked.revoke();
  check(!revoked.current(binding,&object,error),"explicit revocation invalidates future receipt");
  std::cout<<"private NoUSB state: "<<checks<<" synthetic checks PASS; no Native proof\n";
}
