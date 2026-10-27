// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/Cell/Modules/cellSysutil.h"
#include "emucap_rpcs3_bgm_state.h"
#include "emucap_rpcs3.h"
#include <cstdlib>
#include <iostream>
namespace m=emucap_rpcs3::bgm_state;
namespace {unsigned checks=0;emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
namespace logs {registerer::registerer(channel&) {}}
int main(){
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;const auto gen=pause.request_pause();
  check(pause.wait_until_quiescent(gen),"real frozen generation");
  m::FrozenBoundary b{gen,true};m::State baseline,out;std::string error;
  CellSysutilBgmPlaybackStatus status{};CellSysutilBgmPlaybackExtraParam param{};
  check(m::project(&status,&param,b,baseline,error),"actual native status and parameters");
  check(m::project(&status,&param,b,out,error)&&out==baseline,"repeated state stable");
  auto changed=[&](const char* why,auto change,auto restore){change();check(m::project(&status,&param,b,out,error)&&out!=baseline,why);restore();};
  changed("player state retained",[&]{status.playerState=1;},[&]{status.playerState=0;});
  changed("enabled state retained",[&]{status.enableState=1;},[&]{status.enableState=0;});
  changed("last content ID byte retained",[&]{status.contentId[15]=static_cast<char>(0x80);},[&]{status.contentId[15]=0;});
  changed("fade ratio retained",[&]{status.currentFadeRatio=255;},[&]{status.currentFadeRatio=0;});
  changed("guest returned reserved tail retained",[&]{status.reserved[12]=static_cast<char>(0xff);},[&]{status.reserved[12]=0;});
  changed("signed big endian fade parameter retained",[&]{param.gameBgmFadeOutTime=-1;},[&]{param.gameBgmFadeOutTime=0;});
  changed("parameter reserved tail retained",[&]{param.reserved[7]=static_cast<char>(0xff);},[&]{param.reserved[7]=0;});
  check(m::project(nullptr,nullptr,b,out,error)&&out!=baseline,"absence distinct from initialized zero state");
  out=baseline;check(!m::project(&status,nullptr,b,out,error)&&out==baseline,"incomplete native fields reject atomically");
  check(!m::project(&status,&param,{gen,false},out,error),"all writer exclusion required");
  check(!m::project(&status,&param,{gen+1,true},out,error),"actual generation required");
  check(pause.resume(gen),"resume");
  check(!m::project(&status,&param,b,out,error),"resumed capture rejects");
  std::cout<<"rpcs3_bgm_state: "<<checks<<" checks PASS\n";
}
