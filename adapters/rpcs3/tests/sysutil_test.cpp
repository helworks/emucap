// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_sysutil.h"
#include "emucap_rpcs3.h"
#include <cstdlib>
#include <iostream>
namespace s=emucap_rpcs3::sysutil;
namespace {unsigned checks=0;emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
int main(){
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;
  const auto generation=pause.request_pause();
  check(pause.wait_until_quiescent(generation),"actual frozen boundary");
  s::FrozenBoundary b{generation,true};s::View view;view.present=true;view.abort_queues.resize(5);
  s::State baseline,out;std::string error;
  check(s::project(view,b,baseline,error),"complete idle native callback manager");
  check(s::project(view,b,out,error)&&out==baseline,"repeat stable");
  view.dispatchers[31]={0x100,0x12345678};
  check(s::project(view,b,out,error)&&out!=baseline,"last guest dispatcher retained");
  view.dispatchers[31]={};view.callbacks[3]={0x87654321,0x12345678};
  check(s::project(view,b,out,error)&&out!=baseline,"last guest callback and userdata retained");
  view.callbacks[3]={};view.read_counter=0x123456789abcdef0ull;
  check(s::project(view,b,out,error)&&out!=baseline,"full read counter retained");
  view.read_counter=0;view.callback_id_assigner=999;
  check(s::project(view,b,out,error)&&out!=baseline,"global callback assigner retained");
  view.callback_id_assigner=0;view.draw_started=true;
  check(s::project(view,b,out,error)&&out!=baseline,"draw protocol state retained");
  view.draw_started=false;out=baseline;view.registered_pending=true;
  check(!s::project(view,b,out,error)&&out==baseline,"opaque pending closure rejects atomically");
  view.registered_pending=false;view.abort_queues[4]=true;
  check(!s::project(view,b,out,error)&&out==baseline,"retained abort handle queue rejects");
  view.abort_queues[4]=false;view.active_dispatch_calls=1;
  check(!s::project(view,b,out,error)&&out==baseline,"popped local callbacks cannot disappear from witness");
  view.active_dispatch_calls=0;
  check(s::active_dispatches()==0,"no active native callback frame");
  {s::DispatchCall a;check(s::active_dispatches()==1,"real dispatch guard enters");
    {s::DispatchCall c;check(s::active_dispatches()==2,"nested calls counted");}
    check(s::active_dispatches()==1,"nested return restores count");}
  check(s::active_dispatches()==0,"native guard unwinds");
  check(!s::project(view,{generation,false},out,error),"writer exclusion required");
  check(!s::project(view,{generation+1,true},out,error),"actual generation required");
  check(pause.resume(generation),"resume");
  check(!s::project(view,b,out,error),"resumed manager cannot project");
  std::cout<<"rpcs3_sysutil: "<<checks<<" checks PASS\n";
}
