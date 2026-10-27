// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_small_metadata.h"
#include "emucap_rpcs3.h"
#include <cstdlib>
#include <iostream>
namespace m=emucap_rpcs3::small_metadata;
namespace {unsigned checks=0;emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
int main(){
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;const auto gen=pause.request_pause();
  check(pause.wait_until_quiescent(gen),"actual generation");
  m::FrozenBoundary b{gen,true};m::View view;view.exec_present=view.eula_present=view.trophy_present=true;
  m::State baseline,out;std::string error;
  check(m::project(view,b,baseline,error),"three complete scalar/string families");
  check(m::project(view,b,out,error)&&out==baseline,"repeat state stable");
  view.execdata=0x80000000u;
  check(m::project(view,b,out,error)&&out!=baseline,"full exit-data bits retained");
  view.execdata=0;view.eula_status=0xffffffffu;
  check(m::project(view,b,out,error)&&out!=baseline,"all enum status bits retained");
  view.eula_status=0;view.trophy_name=std::string("A\0tail",6);
  check(m::project(view,b,out,error)&&out!=baseline,"name suffix after embedded NUL retained");
  const auto named=out;view.trophy_name.back()='x';
  check(m::project(view,b,out,error)&&out!=named,"final name byte retained");
  view.trophy_name.clear();view.eula_check_registered=true;out=baseline;
  check(!m::project(view,b,out,error)&&out==baseline,"opaque pending EULA check closure unsupported atomically");
  view.eula_check_registered=false;view.eula_show_registered=true;
  check(!m::project(view,b,out,error)&&out==baseline,"opaque pending EULA show closure unsupported");
  view={};check(m::project(view,b,out,error)&&out!=baseline,"FXO absence distinct from initialized empty");
  view.execdata=1;
  check(!m::project(view,b,out,error),"absent object cannot contain data");
  view={};check(!m::project(view,{gen,false},out,error),"full writer/lifetime exclusion required");
  check(!m::project(view,{gen+1,true},out,error),"actual coordinator generation required");
  check(pause.resume(gen),"resume");
  check(!m::project(view,b,out,error),"resumed metadata rejects");
  std::cout<<"rpcs3_small_metadata: "<<checks<<" checks PASS\n";
}
